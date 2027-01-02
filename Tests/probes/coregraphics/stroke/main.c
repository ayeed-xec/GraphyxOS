// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Which bytes does a stroke store? Thin and hairline widths, caps, joins and the miter
// limit, closed and degenerate subpaths, dashes, the pen under a scaled CTM, curves,
// the rect and segment shortcuts, a stroke turned into a path, and a stroke that
// overlaps itself at alpha one half.
//
// All canvases are alpha-only and 24x24 unless the case says otherwise, and the stroke
// is opaque. The y axis points up: the pixel that covers y = n .. n+1 is memory row
// 23-n (11-n on a 12x12 canvas). Rows are printed top row first; a case that prints only
// a part of the canvas gives the first column as col0 and the true row number.

#include "../cg.h"

static struct cg_canvas canvas(size_t width, size_t height)
{
    struct cg_canvas c = cg_canvas_alpha(width, height);
    CGContextSetGrayFillColor(c.context, 0, 1);
    CGContextSetGrayStrokeColor(c.context, 0, 1);
    return c;
}

// Prints the columns x0 .. x0+w-1 of the rows y0 .. y0+h-1.
__attribute__((format(printf, 7, 8))) static void crop(const char *check, const struct cg_canvas *c,
                                                       size_t x0, size_t y0, size_t w, size_t h,
                                                       const char *fmt, ...)
{
    char name[160];
    char text[2 * 64 + 1];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(name, sizeof(name), fmt, ap);
    va_end(ap);
    for (size_t y = y0; y < y0 + h; y++)
        probe_note(check, "case=%s row=%zu col0=%zu hex=%s", name, y, x0,
                   cg_hex(text, c->bytes + y * c->row + x0, w));
}

__attribute__((format(printf, 3, 4))) static void rows(const char *check, const struct cg_canvas *c,
                                                       const char *fmt, ...)
{
    char name[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(name, sizeof(name), fmt, ap);
    va_end(ap);
    cg_canvas_rows(check, name, c);
}

static bool same(const struct cg_canvas *a, const struct cg_canvas *b)
{
    return memcmp(a->bytes, b->bytes, a->height * a->row) == 0;
}

static void count(const struct cg_canvas *c, unsigned *pixels, unsigned long *sum)
{
    *pixels = 0;
    *sum = 0;
    for (size_t i = 0; i < c->height * c->row; i++) {
        *pixels += c->bytes[i] != 0;
        *sum += c->bytes[i];
    }
}

static void segment(CGContextRef context, double x0, double y0, double x1, double y1)
{
    CGContextBeginPath(context);
    CGContextMoveToPoint(context, x0, y0);
    CGContextAddLineToPoint(context, x1, y1);
}

static const struct {
    const char *name;
    CGLineCap cap;
} caps[] = {{"butt", kCGLineCapButt}, {"round", kCGLineCapRound}, {"square", kCGLineCapSquare}};

static const struct {
    const char *name;
    CGLineJoin join;
} joins[] = {{"miter", kCGLineJoinMiter}, {"round", kCGLineJoinRound}, {"bevel", kCGLineJoinBevel}};

static void line(void)
{
    static const struct {
        const char *name;
        double position, width;
        bool antialias;
    } cases[] = {{"at4-w1", 4, 1, true},
                 {"at4.5-w1", 4.5, 1, true},
                 {"at4.25-w1", 4.25, 1, true},
                 {"at4.5-w2", 4.5, 2, true},
                 {"at4-w2", 4, 2, true},
                 {"at4.5-w0.5", 4.5, 0.5, true},
                 {"at4.5-w0.1", 4.5, 0.1, true},
                 {"at4.5-w0.01", 4.5, 0.01, true},
                 {"at4.5-w0", 4.5, 0, true},
                 {"at4-w0", 4, 0, true},
                 {"at4-w1-aliased", 4, 1, false},
                 {"at4.5-w1-aliased", 4.5, 1, false},
                 {"at4.25-w1-aliased", 4.25, 1, false},
                 {"at4.5-w0-aliased", 4.5, 0, false}};
    struct cg_canvas c = canvas(24, 24);

    // Horizontal from (2,p) to (10,p): rows 16..22 are y = 7 down to 1.
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        cg_canvas_clear(&c);
        CGContextSetShouldAntialias(c.context, cases[i].antialias);
        CGContextSetLineWidth(c.context, cases[i].width);
        segment(c.context, 2, cases[i].position, 10, cases[i].position);
        CGContextStrokePath(c.context);
        crop("line", &c, 0, 16, 13, 7, "horizontal-%s", cases[i].name);
    }
    // Vertical from (p,2) to (p,10): rows 12..23 are y = 11 down to 0.
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        cg_canvas_clear(&c);
        CGContextSetShouldAntialias(c.context, cases[i].antialias);
        CGContextSetLineWidth(c.context, cases[i].width);
        segment(c.context, cases[i].position, 2, cases[i].position, 10);
        CGContextStrokePath(c.context);
        crop("line", &c, 0, 12, 8, 12, "vertical-%s", cases[i].name);
    }
    CGContextSetShouldAntialias(c.context, true);
    for (int width = 1; width <= 3; width += 2) {
        cg_canvas_clear(&c);
        CGContextSetLineWidth(c.context, width);
        segment(c.context, 2, 2, 20, 14);
        CGContextStrokePath(c.context);
        rows("line", &c, "diagonal-2,2-to-20,14-w%d", width);
    }
    cg_canvas_free(&c);
}

static void cap(void)
{
    struct cg_canvas c = canvas(24, 24);

    for (size_t i = 0; i < 3; i++) {
        cg_canvas_clear(&c);
        CGContextSetLineWidth(c.context, 4);
        CGContextSetLineCap(c.context, caps[i].cap);
        segment(c.context, 6, 12, 16, 12);
        CGContextStrokePath(c.context);
        crop("cap", &c, 0, 7, 24, 10, "horizontal-w4-%s", caps[i].name);
    }
    for (size_t i = 0; i < 3; i++) {
        cg_canvas_clear(&c);
        CGContextSetLineWidth(c.context, 4);
        CGContextSetLineCap(c.context, caps[i].cap);
        segment(c.context, 6, 6, 16, 14);
        CGContextStrokePath(c.context);
        rows("cap", &c, "diagonal-6,6-to-16,14-w4-%s", caps[i].name);
    }
    cg_canvas_free(&c);
}

// Two arms of length 14 that meet at (12,4) with the interior angle `degrees`.
static void corner(CGContextRef context, double degrees)
{
    double half = degrees * M_PI / 360;
    CGContextBeginPath(context);
    CGContextMoveToPoint(context, 12 - 14 * sin(half), 4 + 14 * cos(half));
    CGContextAddLineToPoint(context, 12, 4);
    CGContextAddLineToPoint(context, 12 + 14 * sin(half), 4 + 14 * cos(half));
}

static void join(void)
{
    static const CGPoint points[] = {{4, 4}, {12, 18}, {20, 4}};
    static const double limits[] = {1, 2, 4, 10};
    static const double angles[] = {59, 59.9, 60, 60.1, 61};
    struct cg_canvas c = canvas(24, 24);

    for (size_t i = 0; i < 3; i++) {
        cg_canvas_clear(&c);
        CGContextSetLineWidth(c.context, 4);
        CGContextSetLineJoin(c.context, joins[i].join);
        CGContextAddLines(c.context, points, 3);
        CGContextStrokePath(c.context);
        rows("join", &c, "polyline-w4-%s", joins[i].name);
    }
    CGContextSetLineJoin(c.context, kCGLineJoinMiter);
    for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); i++) {
        cg_canvas_clear(&c);
        CGContextSetMiterLimit(c.context, limits[i]);
        CGContextAddLines(c.context, points, 3);
        CGContextStrokePath(c.context);
        rows("join", &c, "polyline-w4-miter-limit-%g", limits[i]);
    }
    // Limit 2 turns a miter into a bevel at the interior angle 2 * asin(1/2) = 60 degrees.
    for (int limit = 2; limit <= 10; limit += 8) {
        for (size_t i = 0; i < sizeof(angles) / sizeof(angles[0]); i++) {
            unsigned pixels;
            unsigned long sum;
            cg_canvas_clear(&c);
            CGContextSetLineJoin(c.context, kCGLineJoinMiter);
            CGContextSetMiterLimit(c.context, limit);
            corner(c.context, angles[i]);
            CGContextStrokePath(c.context);
            count(&c, &pixels, &sum);
            probe_note("join", "case=limit%d-deg%g pixels=%u sum=%lu", limit, angles[i], pixels,
                       sum);
            if (limit != 2)
                continue;
            cg_canvas_clear(&c);
            CGContextSetLineJoin(c.context, kCGLineJoinBevel);
            corner(c.context, angles[i]);
            CGContextStrokePath(c.context);
            count(&c, &pixels, &sum);
            probe_note("join", "case=bevel-deg%g pixels=%u sum=%lu", angles[i], pixels, sum);
        }
    }
    cg_canvas_free(&c);
}

static void closed(void)
{
    static const CGPoint triangle[] = {{5, 5}, {19, 5}, {12, 19}};
    static const CGPoint square[] = {{6, 6}, {18, 6}, {18, 18}, {6, 18}, {6, 6}};
    struct cg_canvas c = canvas(24, 24);

    CGContextSetLineWidth(c.context, 3);
    for (size_t i = 0; i < 3; i++) {
        CGContextSetLineJoin(c.context, joins[i].join);
        cg_canvas_clear(&c);
        CGContextAddLines(c.context, triangle, 3);
        CGContextClosePath(c.context);
        CGContextStrokePath(c.context);
        rows("closed", &c, "triangle-w3-%s", joins[i].name);

        cg_canvas_clear(&c);
        CGContextAddLines(c.context, square, 4);
        CGContextClosePath(c.context);
        CGContextStrokePath(c.context);
        rows("closed", &c, "square-w3-%s", joins[i].name);
    }
    // Four lines back to the start without a close: a join or two caps at (6,6)?
    CGContextSetLineJoin(c.context, kCGLineJoinMiter);
    cg_canvas_clear(&c);
    CGContextAddLines(c.context, square, 5);
    CGContextStrokePath(c.context);
    rows("closed", &c, "square-unclosed-w3-miter");
    // Five points and then a close, so the last line has no length.
    cg_canvas_clear(&c);
    CGContextAddLines(c.context, square, 5);
    CGContextClosePath(c.context);
    CGContextStrokePath(c.context);
    rows("closed", &c, "square-back-to-start-then-close-w3-miter");
    cg_canvas_free(&c);
}

static void degenerate(void)
{
    static const CGPoint bend[] = {{2, 2}, {6, 6}, {10, 2}};
    static const CGPoint bend_twice[] = {{2, 2}, {6, 6}, {6, 6}, {10, 2}};
    struct cg_canvas c = canvas(12, 12);
    struct cg_canvas d = canvas(12, 12);
    unsigned pixels;
    unsigned long sum;

    CGContextSetLineWidth(c.context, 6);
    for (size_t i = 0; i < 3; i++) {
        CGContextSetLineCap(c.context, caps[i].cap);

        cg_canvas_clear(&c);
        segment(c.context, 6, 6, 6, 6);
        CGContextStrokePath(c.context);
        rows("degenerate", &c, "12x12-line-to-same-point-w6-%s", caps[i].name);

        cg_canvas_clear(&c);
        CGContextBeginPath(c.context);
        CGContextMoveToPoint(c.context, 6, 6);
        CGContextClosePath(c.context);
        CGContextStrokePath(c.context);
        rows("degenerate", &c, "12x12-move-close-w6-%s", caps[i].name);

        cg_canvas_clear(&c);
        CGContextBeginPath(c.context);
        CGContextMoveToPoint(c.context, 6, 6);
        CGContextStrokePath(c.context);
        count(&c, &pixels, &sum);
        probe_note("degenerate", "case=12x12-move-alone-w6-%s pixels=%u sum=%lu", caps[i].name,
                   pixels, sum);

        // A line to the same point and then a close.
        cg_canvas_clear(&c);
        segment(c.context, 6, 6, 6, 6);
        CGContextClosePath(c.context);
        CGContextStrokePath(c.context);
        count(&c, &pixels, &sum);
        probe_note("degenerate", "case=12x12-line-to-same-point-close-w6-%s pixels=%u sum=%lu",
                   caps[i].name, pixels, sum);
    }

    // A line of no length in the middle of a polyline, against the polyline without it.
    CGContextSetLineCap(c.context, kCGLineCapButt);
    CGContextSetLineWidth(c.context, 3);
    CGContextSetLineWidth(d.context, 3);
    for (size_t i = 0; i < 3; i++) {
        cg_canvas_clear(&c);
        cg_canvas_clear(&d);
        CGContextSetLineJoin(c.context, joins[i].join);
        CGContextSetLineJoin(d.context, joins[i].join);
        CGContextAddLines(c.context, bend_twice, 4);
        CGContextStrokePath(c.context);
        CGContextAddLines(d.context, bend, 3);
        CGContextStrokePath(d.context);
        probe_note("degenerate", "case=12x12-zero-line-inside-w3-%s equal-to-without=%d",
                   joins[i].name, same(&c, &d));
        if (i == 0)
            rows("degenerate", &c, "12x12-zero-line-inside-w3-%s", joins[i].name);
    }
    cg_canvas_free(&c);
    cg_canvas_free(&d);
}

static void dashed(struct cg_canvas *c, const char *name, double phase, const CGFloat *lengths,
                   size_t n, CGLineCap line_cap)
{
    cg_canvas_clear(c);
    CGContextSetLineWidth(c->context, 2);
    CGContextSetLineCap(c->context, line_cap);
    CGContextSetLineDash(c->context, phase, lengths, n);
    segment(c->context, 2, 12, 22, 12);
    CGContextStrokePath(c->context);
    crop("dash", c, 0, 9, 24, 6, "%s", name);
}

static void dash(void)
{
    static const CGFloat four_two[] = {4, 2};
    static const CGFloat three[] = {3};
    static const CGFloat dots[] = {0, 4};
    static const CGFloat fine[] = {1e-3, 1e-3};
    static const CGFloat five_three[] = {5, 3};
    static const CGFloat two_one[] = {2, 1};
    static const CGFloat three_odd[] = {3, 1, 2};
    struct cg_canvas c = canvas(24, 24);
    struct cg_canvas d = canvas(24, 24);
    unsigned pixels;
    unsigned long sum;

    // The line (2,12)-(22,12), width 2; rows 9..14 are y = 14 down to 9.
    dashed(&c, "4-2-phase0-butt", 0, four_two, 2, kCGLineCapButt);
    memcpy(d.bytes, c.bytes, c.height * c.row);
    dashed(&c, "4-2-phase1-butt", 1, four_two, 2, kCGLineCapButt);
    dashed(&c, "4-2-phase-1-butt", -1, four_two, 2, kCGLineCapButt);
    dashed(&c, "4-2-phase6.5-butt", 6.5, four_two, 2, kCGLineCapButt);
    dashed(&c, "3-phase0-butt", 0, three, 1, kCGLineCapButt);
    dashed(&c, "3-1-2-phase0-butt", 0, three_odd, 3, kCGLineCapButt);
    dashed(&c, "0-4-phase0-round", 0, dots, 2, kCGLineCapRound);
    dashed(&c, "0-4-phase0-butt", 0, dots, 2, kCGLineCapButt);
    dashed(&c, "0-4-phase0-square", 0, dots, 2, kCGLineCapSquare);
    dashed(&c, "4-2-phase0-round", 0, four_two, 2, kCGLineCapRound);
    dashed(&c, "4-2-phase0-square", 0, four_two, 2, kCGLineCapSquare);

    // Count 0 and NULL lengths after a dash was set: solid again?
    CGContextSetLineDash(c.context, 0, four_two, 2);
    dashed(&c, "null-lengths-count0", 0, NULL, 0, kCGLineCapButt);
    CGContextSetLineDash(c.context, 0, four_two, 2);
    dashed(&c, "lengths-count0", 0, four_two, 0, kCGLineCapButt);

    cg_canvas_clear(&c);
    CGContextSetLineDash(c.context, 0, fine, 2);
    segment(c.context, 2, 12, 22, 12);
    CGContextStrokePath(c.context);
    count(&c, &pixels, &sum);
    probe_note("dash", "case=1e-3-1e-3 pixels=%u sum=%lu", pixels, sum);
    cg_canvas_clear(&c);
    CGContextSetLineDash(c.context, 0, NULL, 0);
    segment(c.context, 2, 12, 22, 12);
    CGContextStrokePath(c.context);
    count(&c, &pixels, &sum);
    probe_note("dash", "case=solid pixels=%u sum=%lu", pixels, sum);

    // A closed square: does the dash that is cut by the start point get a join there?
    for (size_t i = 0; i < 2; i++) {
        cg_canvas_clear(&c);
        CGContextSetLineWidth(c.context, 3);
        CGContextSetLineJoin(c.context, joins[i].join);
        CGContextSetLineDash(c.context, i == 0 ? 0 : 2, five_three, 2);
        CGContextAddRect(c.context, CGRectMake(5, 5, 14, 14));
        CGContextStrokePath(c.context);
        rows("dash", &c, "closed-square-5-3-phase%d-w3-%s", i == 0 ? 0 : 2, joins[i].name);
    }
    CGContextSetLineJoin(c.context, kCGLineJoinMiter);

    // Under a CTM of scale 2, lengths {2,1} and width 1 on the line (1,6)-(11,6): the
    // same device geometry as {4,2} and width 2 if the lengths are in user space.
    cg_canvas_clear(&c);
    CGContextSaveGState(c.context);
    CGContextScaleCTM(c.context, 2, 2);
    CGContextSetLineWidth(c.context, 1);
    CGContextSetLineDash(c.context, 0, two_one, 2);
    segment(c.context, 1, 6, 11, 6);
    CGContextStrokePath(c.context);
    CGContextRestoreGState(c.context);
    crop("dash", &c, 0, 9, 24, 6, "scale2-dash-set-after-scale-2-1");
    probe_note("dash", "case=scale2-dash-set-after-scale-2-1 equal-to-4-2-unscaled=%d",
               same(&c, &d));

    // The dash and the width set before the scale, the path and the stroke after.
    cg_canvas_clear(&c);
    CGContextSaveGState(c.context);
    CGContextSetLineWidth(c.context, 1);
    CGContextSetLineDash(c.context, 0, two_one, 2);
    CGContextScaleCTM(c.context, 2, 2);
    segment(c.context, 1, 6, 11, 6);
    CGContextStrokePath(c.context);
    CGContextRestoreGState(c.context);
    probe_note("dash", "case=scale2-dash-set-before-scale-2-1 equal-to-4-2-unscaled=%d",
               same(&c, &d));

    // The path built before the scale, the stroke after it.
    cg_canvas_clear(&c);
    CGContextSaveGState(c.context);
    CGContextSetLineWidth(c.context, 1);
    CGContextSetLineDash(c.context, 0, two_one, 2);
    segment(c.context, 2, 12, 22, 12);
    CGContextScaleCTM(c.context, 2, 2);
    CGContextStrokePath(c.context);
    CGContextRestoreGState(c.context);
    probe_note("dash", "case=path-before-scale2-stroke-after equal-to-4-2-unscaled=%d",
               same(&c, &d));

    cg_canvas_free(&c);
    cg_canvas_free(&d);
}

static void scale(void)
{
    struct cg_canvas c = canvas(24, 24);

    // A circle of radius 3 about (4,12) under scale (3,1): an ellipse about (12,12).
    CGContextSaveGState(c.context);
    CGContextScaleCTM(c.context, 3, 1);
    CGContextSetLineWidth(c.context, 2);
    CGContextAddEllipseInRect(c.context, CGRectMake(1, 9, 6, 6));
    CGContextStrokePath(c.context);
    CGContextRestoreGState(c.context);
    crop("scale", &c, 0, 6, 24, 12, "circle-r3-w2-scale-3,1");

    cg_canvas_clear(&c);
    CGContextSaveGState(c.context);
    CGContextScaleCTM(c.context, 0.1, 0.1);
    CGContextSetLineWidth(c.context, 1);
    segment(c.context, 20, 125, 220, 125);
    CGContextStrokePath(c.context);
    CGContextRestoreGState(c.context);
    crop("scale", &c, 0, 9, 24, 5, "line-y125-w1-scale-0.1");

    cg_canvas_clear(&c);
    CGContextSaveGState(c.context);
    CGContextScaleCTM(c.context, 10, 10);
    CGContextSetLineWidth(c.context, 1);
    segment(c.context, 0.2, 1.2, 2.2, 1.2);
    CGContextStrokePath(c.context);
    CGContextRestoreGState(c.context);
    crop("scale", &c, 0, 4, 24, 14, "line-y1.2-w1-scale-10");

    // Width 2 under scale (1, 0.25): a horizontal and a vertical line.
    cg_canvas_clear(&c);
    CGContextSaveGState(c.context);
    CGContextScaleCTM(c.context, 1, 0.25);
    CGContextSetLineWidth(c.context, 2);
    segment(c.context, 2, 50, 10, 50);
    CGContextStrokePath(c.context);
    segment(c.context, 16.5, 20, 16.5, 80);
    CGContextStrokePath(c.context);
    CGContextRestoreGState(c.context);
    rows("scale", &c, "lines-w2-scale-1,0.25");

    cg_canvas_free(&c);
}

static void curve(void)
{
    struct cg_canvas c = canvas(24, 24);

    CGContextSetLineWidth(c.context, 3);
    for (size_t i = 0; i < 3; i++) {
        CGContextSetLineJoin(c.context, joins[i].join);

        cg_canvas_clear(&c);
        CGContextBeginPath(c.context);
        CGContextMoveToPoint(c.context, 3, 4);
        CGContextAddQuadCurveToPoint(c.context, 12, 26, 21, 4);
        CGContextStrokePath(c.context);
        rows("curve", &c, "quad-w3-%s", joins[i].name);

        cg_canvas_clear(&c);
        CGContextBeginPath(c.context);
        CGContextMoveToPoint(c.context, 4, 4);
        CGContextAddCurveToPoint(c.context, 20, 20, 4, 20, 20, 4);
        CGContextStrokePath(c.context);
        rows("curve", &c, "cubic-cusp-w3-%s", joins[i].name);

        cg_canvas_clear(&c);
        CGContextBeginPath(c.context);
        CGContextMoveToPoint(c.context, 4, 4);
        CGContextAddCurveToPoint(c.context, 30, 22, -6, 22, 20, 4);
        CGContextStrokePath(c.context);
        rows("curve", &c, "cubic-loop-w3-%s", joins[i].name);
    }
    CGContextSetLineJoin(c.context, kCGLineJoinMiter);
    cg_canvas_clear(&c);
    CGContextSetLineWidth(c.context, 1);
    CGContextStrokeEllipseInRect(c.context, CGRectMake(4, 4, 16, 16));
    rows("curve", &c, "stroke-ellipse-r8-centre-12,12-w1");
    cg_canvas_free(&c);
}

static void rect(void)
{
    static const struct {
        const char *name;
        CGRect rect;
    } cases[] = {{"5,6,14,11", {{5, 6}, {14, 11}}},
                 {"5.5,6.5,13,10", {{5.5, 6.5}, {13, 10}}},
                 {"negative-19,17,-14,-11", {{19, 17}, {-14, -11}}},
                 {"zero-size-at-12,12", {{12, 12}, {0, 0}}},
                 {"zero-width-12,6,0,11", {{12, 6}, {0, 11}}}};
    struct cg_canvas c = canvas(24, 24);
    struct cg_canvas d = canvas(24, 24);

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        cg_canvas_clear(&c);
        CGContextSetLineWidth(c.context, 3);
        CGContextStrokeRect(c.context, cases[i].rect);
        rows("rect", &c, "stroke-rect-w3-%s", cases[i].name);

        cg_canvas_clear(&d);
        CGContextSetLineWidth(d.context, 1);
        CGContextStrokeRectWithWidth(d.context, cases[i].rect, 3);
        probe_note("rect", "case=stroke-rect-with-width-3-%s equal=%d", cases[i].name,
                   same(&c, &d));

        cg_canvas_clear(&d);
        CGContextSetLineWidth(d.context, 3);
        CGContextAddRect(d.context, cases[i].rect);
        CGContextStrokePath(d.context);
        probe_note("rect", "case=add-rect-stroke-path-w3-%s equal=%d", cases[i].name, same(&c, &d));
    }

    // Does CGContextStrokeRectWithWidth leave its width behind as the line width?
    cg_canvas_clear(&c);
    cg_canvas_clear(&d);
    CGContextSetLineWidth(c.context, 1);
    CGContextStrokeRectWithWidth(c.context, CGRectMake(5, 6, 14, 11), 3);
    cg_canvas_clear(&c);
    segment(c.context, 4, 12, 20, 12);
    CGContextStrokePath(c.context);
    CGContextSetLineWidth(d.context, 1);
    segment(d.context, 4, 12, 20, 12);
    CGContextStrokePath(d.context);
    probe_note("rect", "case=line-width-after-stroke-rect-with-width equal-to-width-1=%d",
               same(&c, &d));

    // Does CGContextStrokeRect use the line join of the context?
    cg_canvas_clear(&c);
    CGContextSetLineWidth(c.context, 3);
    CGContextSetLineJoin(c.context, kCGLineJoinRound);
    CGContextStrokeRect(c.context, CGRectMake(5, 6, 14, 11));
    rows("rect", &c, "stroke-rect-w3-round-join-5,6,14,11");

    cg_canvas_free(&c);
    cg_canvas_free(&d);
}

static void segments_odd(void)
{
    static const CGPoint points[] = {{3, 4}, {20, 4}, {3, 8}, {20, 14}, {12, 20}};
    struct cg_canvas c = canvas(24, 24);

    CGContextSetLineWidth(c.context, 2);
    CGContextStrokeLineSegments(c.context, points, 5);
    rows("segments", &c, "five-points-w2");
    cg_canvas_free(&c);
}

static void segments_none(void)
{
    static const CGPoint points[] = {{3, 4}, {20, 4}};
    struct cg_canvas c = canvas(24, 24);
    unsigned pixels;
    unsigned long sum;

    CGContextSetLineWidth(c.context, 2);
    CGContextStrokeLineSegments(c.context, points, 0);
    count(&c, &pixels, &sum);
    probe_note("segments", "case=count-0 pixels=%u sum=%lu", pixels, sum);
    CGContextStrokeLineSegments(c.context, NULL, 0);
    count(&c, &pixels, &sum);
    probe_note("segments", "case=null-count-0 pixels=%u sum=%lu", pixels, sum);
    CGContextStrokeLineSegments(c.context, points, 1);
    count(&c, &pixels, &sum);
    probe_note("segments", "case=count-1 pixels=%u sum=%lu", pixels, sum);
    cg_canvas_free(&c);
}

static void segments(void)
{
    static const CGPoint points[] = {{3, 4}, {20, 4}, {3, 8}, {20, 14}};
    struct cg_canvas c = canvas(24, 24);
    struct cg_canvas d = canvas(24, 24);

    CGContextSetLineWidth(c.context, 2);
    // A path that is already there: is it kept, stroked too, or dropped?
    CGContextMoveToPoint(c.context, 12, 16);
    CGContextAddLineToPoint(c.context, 12, 22);
    CGContextStrokeLineSegments(c.context, points, 4);
    rows("segments", &c, "four-points-w2");
    probe_note("segments", "case=four-points-w2 path-empty-after=%d",
               CGContextIsPathEmpty(c.context));

    CGContextSetLineWidth(d.context, 2);
    segment(d.context, 3, 4, 20, 4);
    CGContextMoveToPoint(d.context, 3, 8);
    CGContextAddLineToPoint(d.context, 20, 14);
    CGContextStrokePath(d.context);
    probe_note("segments", "case=four-points-w2 equal-to-two-subpaths-stroked=%d", same(&c, &d));

    cg_canvas_free(&c);
    cg_canvas_free(&d);
    cg_child("segments", "five-points-w2", segments_odd);
    cg_child("segments", "count-0-and-1", segments_none);
}

static void add_shape(CGContextRef context, int shape)
{
    static const CGPoint points[] = {{4, 4}, {12, 18}, {20, 4}};
    static const CGFloat four_two[] = {4, 2};

    CGContextBeginPath(context);
    CGContextSetLineDash(context, 0, NULL, 0);
    CGContextSetLineCap(context, kCGLineCapButt);
    switch (shape) {
    case 0:
        CGContextSetLineWidth(context, 4);
        CGContextAddLines(context, points, 3);
        break;
    case 1:
        CGContextSetLineWidth(context, 2);
        CGContextAddEllipseInRect(context, CGRectMake(4, 4, 16, 16));
        break;
    case 2:
        CGContextSetLineWidth(context, 2);
        CGContextSetLineDash(context, 0, four_two, 2);
        CGContextMoveToPoint(context, 2, 12);
        CGContextAddLineToPoint(context, 22, 12);
        break;
    case 3:
        CGContextSetLineWidth(context, 1);
        CGContextMoveToPoint(context, 2, 4.5);
        CGContextAddLineToPoint(context, 22, 4.5);
        break;
    case 4:
        CGContextSetLineWidth(context, 6);
        CGContextSetLineCap(context, kCGLineCapRound);
        CGContextMoveToPoint(context, 6, 6);
        CGContextAddLineToPoint(context, 18, 18);
        CGContextAddLineToPoint(context, 18, 6);
        CGContextAddLineToPoint(context, 6, 18);
        break;
    default:
        CGContextSetLineWidth(context, 0.5);
        CGContextMoveToPoint(context, 2, 2);
        CGContextAddLineToPoint(context, 20, 14);
        break;
    }
}

static void replace(void)
{
    static const char *const names[] = {"polyline-w4",  "circle-r8-w2",      "dashed-line-w2",
                                        "line-y4.5-w1", "crossing-w6-round", "diagonal-w0.5"};
    struct cg_canvas c = canvas(24, 24);
    struct cg_canvas d = canvas(24, 24);

    for (int shape = 0; shape < 6; shape++) {
        unsigned differing = 0, largest = 0;
        cg_canvas_clear(&c);
        cg_canvas_clear(&d);
        add_shape(c.context, shape);
        CGContextStrokePath(c.context);
        add_shape(d.context, shape);
        CGContextReplacePathWithStrokedPath(d.context);
        CGContextFillPath(d.context);
        for (size_t i = 0; i < c.height * c.row; i++) {
            unsigned difference = (unsigned)abs((int)c.bytes[i] - (int)d.bytes[i]);
            differing += difference != 0;
            if (difference > largest)
                largest = difference;
        }
        probe_note("replace", "case=%s equal=%d differing-pixels=%u largest-difference=%u",
                   names[shape], same(&c, &d), differing, largest);
    }
    // A stroke at width 6 with round caps, made a path and filled with each rule.
    cg_canvas_clear(&d);
    add_shape(d.context, 4);
    CGContextReplacePathWithStrokedPath(d.context);
    CGContextEOFillPath(d.context);
    crop("replace", &d, 4, 6, 16, 12, "crossing-w6-round-stroked-path-even-odd-fill");
    cg_canvas_free(&c);
    cg_canvas_free(&d);
}

static void alpha(void)
{
    struct cg_canvas c = canvas(24, 24);

    CGContextSetLineWidth(c.context, 6);
    CGContextSetAlpha(c.context, 0.5);

    // One subpath that crosses itself; rows 6..17 and columns 4..19 hold the crossing.
    CGContextBeginPath(c.context);
    CGContextMoveToPoint(c.context, 6, 6);
    CGContextAddLineToPoint(c.context, 18, 18);
    CGContextAddLineToPoint(c.context, 18, 6);
    CGContextAddLineToPoint(c.context, 6, 18);
    CGContextStrokePath(c.context);
    crop("alpha", &c, 4, 6, 16, 12, "one-subpath-w6-alpha-half");

    cg_canvas_clear(&c);
    CGContextBeginPath(c.context);
    CGContextMoveToPoint(c.context, 6, 6);
    CGContextAddLineToPoint(c.context, 18, 18);
    CGContextMoveToPoint(c.context, 18, 6);
    CGContextAddLineToPoint(c.context, 6, 18);
    CGContextStrokePath(c.context);
    crop("alpha", &c, 4, 6, 16, 12, "two-subpaths-w6-alpha-half");

    cg_canvas_clear(&c);
    segment(c.context, 6, 6, 18, 18);
    CGContextStrokePath(c.context);
    segment(c.context, 18, 6, 6, 18);
    CGContextStrokePath(c.context);
    crop("alpha", &c, 4, 6, 16, 12, "two-strokes-w6-alpha-half");

    // A line that goes out and comes back over itself.
    cg_canvas_clear(&c);
    CGContextBeginPath(c.context);
    CGContextMoveToPoint(c.context, 6, 12);
    CGContextAddLineToPoint(c.context, 18, 12);
    CGContextAddLineToPoint(c.context, 6, 12);
    CGContextStrokePath(c.context);
    crop("alpha", &c, 4, 6, 16, 12, "out-and-back-w6-alpha-half");

    cg_canvas_free(&c);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    line();
    cap();
    join();
    closed();
    degenerate();
    dash();
    scale();
    curve();
    rect();
    segments();
    replace();
    alpha();
    return 0;
}
