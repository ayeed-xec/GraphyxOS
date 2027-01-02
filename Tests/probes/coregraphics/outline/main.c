// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What coregraphics/stroke and coregraphics/hairline left open about strokes.
//
// Asked here: into which elements macOS makes the outline of a curve that turns sharply, has a
// cusp, a loop, or runs back on itself, from the gentle case to the sharp one in steps; what one
// line shorter than a pixel paints, alone and after a long one; what several points, and points
// beside lines, paint in one stroke; and from which length on dashes finer than a pixel are painted
// one by one.

#include "../cg.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

// ---- outlines ----

struct listing {
    const char *name;
    unsigned count;
};

static void list(void *info, const CGPathElement *element)
{
    static const int points[] = {1, 1, 2, 3, 0};
    static const char letters[] = "MLQCZ";
    struct listing *listing = info;
    char text[3][256];
    const int type = (int)element->type;
    for (int i = 0; i < 3; i++)
        text[i][0] = '\0';
    for (int i = 0; i < points[type]; i++)
        cg_point(text[i], element->points[i]);
    probe_note("outline", "case=%s element=%u type=%c points=%s %s %s", listing->name,
               listing->count++, letters[type], text[0], text[1], text[2]);
}

// Curves from 0,0 to 60,0 whose shape goes from gentle to sharp as `k` goes from 0 to 4.
static void add_curve(CGMutablePathRef path, int shape, int k)
{
    const double part = k / 4.0;
    CGPathMoveToPoint(path, NULL, 0, 0);
    switch (shape) {
    case 0: // the arms cross more and more: no cusp, a cusp at 2, then a loop
        CGPathAddCurveToPoint(path, NULL, 40 + 40 * part, 60, 20 - 40 * part, 60, 60, 0);
        break;
    case 1: // two bends the same way, one flat
        CGPathAddCurveToPoint(path, NULL, 60 * part, 10, 60, 40, 60, 0);
        break;
    case 2: // a turn to the left and then to the right
        CGPathAddCurveToPoint(path, NULL, 60 + 60 * part, 50, -60 * part, -50, 60, 0);
        break;
    case 3: // on one line, running back on itself
        CGPathAddCurveToPoint(path, NULL, 60 + 60 * part, 0, -60 * part, 0, 60, 0);
        break;
    case 4: // a quadratic one that gets narrow
        CGPathAddQuadCurveToPoint(path, NULL, 30, 30 + 400 * part, 60, 0);
        break;
    default: // a quadratic one that runs back
        CGPathAddQuadCurveToPoint(path, NULL, 60 + 60 * part, 0, 60, 0);
        break;
    }
}

static void outline_all(void)
{
    static const char *const shapes[] = {"cross", "flat", "both", "line", "narrow", "back"};
    static const double widths[] = {2, 20};
    for (int shape = 0; shape < (int)COUNT(shapes); shape++)
        for (int k = 0; k < 5; k++)
            for (size_t w = 0; w < COUNT(widths); w++) {
                char name[64];
                CGMutablePathRef path = CGPathCreateMutable();
                add_curve(path, shape, k);
                CGPathRef stroked = CGPathCreateCopyByStrokingPath(
                    path, NULL, widths[w], kCGLineCapButt, kCGLineJoinMiter, 10);
                snprintf(name, sizeof(name), "%s-%d-w%g", shapes[shape], k, widths[w]);
                struct listing listing = {name, 0};
                if (stroked != NULL)
                    CGPathApply(stroked, &listing, list);
                probe_note("outline", "case=%s elements=%u", name, listing.count);
                CGPathRelease(stroked);
                CGPathRelease(path);
            }
}

// The part of a cubic between two places alone. Does macOS cut at the cusp before it makes offsets?
static void cut(void)
{
    static const double ends[][2] = {{0, 0.5}, {0.5, 1}, {0, 0.49}, {0.1, 0.9}};
    const CGPoint p[4] = {{0, 0}, {60, 60}, {0, 60}, {60, 0}};
    for (size_t i = 0; i < COUNT(ends); i++) {
        CGPoint q[4];
        const double a = ends[i][0], b = ends[i][1];
        for (int k = 0; k < 4; k++) { // the blossom at a three times less k and b k times
            const double t[3] = {k > 2 ? b : a, k > 1 ? b : a, k > 0 ? b : a};
            CGPoint r[4];
            memcpy(r, p, sizeof(r));
            for (int level = 0; level < 3; level++)
                for (int j = 0; j < 3 - level; j++)
                    r[j] = CGPointMake(r[j].x + (r[j + 1].x - r[j].x) * t[level],
                                       r[j].y + (r[j + 1].y - r[j].y) * t[level]);
            q[k] = r[0];
        }
        char name[64];
        CGMutablePathRef path = CGPathCreateMutable();
        CGPathMoveToPoint(path, NULL, q[0].x, q[0].y);
        CGPathAddCurveToPoint(path, NULL, q[1].x, q[1].y, q[2].x, q[2].y, q[3].x, q[3].y);
        CGPathRef stroked =
            CGPathCreateCopyByStrokingPath(path, NULL, 4, kCGLineCapButt, kCGLineJoinMiter, 10);
        snprintf(name, sizeof(name), "part-%g-%g", a, b);
        struct listing listing = {name, 0};
        if (stroked != NULL)
            CGPathApply(stroked, &listing, list);
        CGPathRelease(stroked);
        CGPathRelease(path);
    }
}

// ---- thin strokes ----

static void canvas_line(const char *check, const struct cg_canvas *c, const char *name)
{
    char text[2 * 256 + 1];
    must(c->height * c->row <= 256, "a small canvas");
    probe_note(check, "case=%s hex=%s", name, cg_hex(text, c->bytes, c->height * c->row));
}

static void shorter(void)
{
    static const double lengths[] = {0.0625, 0.125, 0.25,   0.375, 0.5, 0.625,
                                     0.6875, 0.75,  0.8125, 0.875, 1,   1.25};
    static const CGPoint directions[] = {{1, 0},      {1, 0.25}, {1, 0.5},
                                         {1, 0.9375}, {0.25, 1}, {-1, 0.5}};
    static const double starts[] = {3, 3.25, 3.5, 3.75};
    struct cg_canvas c = cg_canvas_alpha(7, 7);
    for (int after = 0; after < 2; after++)
        for (size_t d = 0; d < COUNT(directions); d++)
            for (size_t s = 0; s < COUNT(starts); s++)
                for (size_t i = 0; i < COUNT(lengths); i++) {
                    char name[96];
                    const double size =
                        sqrt(directions[d].x * directions[d].x + directions[d].y * directions[d].y);
                    const double x = starts[s], y = 3.375;
                    cg_canvas_clear(&c);
                    if (after) {
                        CGContextMoveToPoint(c.context, x, -5);
                        CGContextAddLineToPoint(c.context, x, y);
                    }
                    else {
                        CGContextMoveToPoint(c.context, x, y);
                    }
                    CGContextAddLineToPoint(c.context, x + lengths[i] * directions[d].x / size,
                                            y + lengths[i] * directions[d].y / size);
                    CGContextStrokePath(c.context);
                    snprintf(name, sizeof(name), "%s-%g,%g-at-%g-%g", after ? "after" : "alone",
                             directions[d].x, directions[d].y, starts[s], lengths[i]);
                    canvas_line("short", &c, name);
                }
    cg_canvas_free(&c);
}

static void points(void)
{
    static const double widths[] = {0.5, 1, 2};
    static const char *const names[] = {
        "one",           "two",         "two-same", "three", "line-then-point", "point-then-line",
        "point-on-line", "closed-point"};
    static const CGLineCap caps[] = {kCGLineCapButt, kCGLineCapRound, kCGLineCapSquare};
    struct cg_canvas c = cg_canvas_alpha(16, 8);
    for (size_t w = 0; w < COUNT(widths); w++)
        for (size_t k = 0; k < COUNT(caps); k++)
            for (int i = 0; i < (int)COUNT(names); i++) {
                char name[96];
                const bool line = i >= 4 && i <= 6;
                cg_canvas_clear(&c);
                CGContextSetLineWidth(c.context, widths[w]);
                CGContextSetLineCap(c.context, caps[k]);
                if (i == 4 || i == 6) {
                    CGContextMoveToPoint(c.context, 1, 1.5);
                    CGContextAddLineToPoint(c.context, 9, 3.5);
                }
                for (int p = 0; p < (i == 3 ? 3 : i == 1 || i == 2 ? 2 : 1); p++) {
                    const double x = i == 2 ? 4.5 : i == 6 ? 5 : line ? 12.5 : 3.25 + 4.5 * p;
                    const double y = i == 6 ? 2.5 : 4.5;
                    CGContextMoveToPoint(c.context, x, y);
                    if (i == 7)
                        CGContextClosePath(c.context);
                    else
                        CGContextAddLineToPoint(c.context, x, y);
                }
                if (i == 5) {
                    CGContextMoveToPoint(c.context, 1, 1.5);
                    CGContextAddLineToPoint(c.context, 9, 3.5);
                }
                CGContextStrokePath(c.context);
                snprintf(name, sizeof(name), "%s-cap%d-w%g", names[i], (int)caps[k], widths[w]);
                canvas_line("points", &c, name);
            }
    cg_canvas_free(&c);
}

// Dashes along a row and along a slope, from far below a pixel to more than one.
static void fine(void)
{
    static const double periods[] = {0.01,  0.02, 0.03, 0.04, 0.05, 0.0625, 0.08, 0.1,
                                     0.125, 0.15, 0.2,  0.25, 0.3,  0.4,    0.5,  0.6,
                                     0.75,  0.9,  1,    1.25, 1.5,  2};
    static const double widths[] = {0.5, 1, 3};
    for (size_t w = 0; w < COUNT(widths); w++)
        for (int slope = 0; slope < 2; slope++)
            for (int share = 1; share < 4; share++)
                for (size_t i = 0; i < COUNT(periods); i++) {
                    char name[96];
                    const double on = periods[i] * share / 4;
                    struct cg_canvas c = cg_canvas_alpha(32, 8);
                    CGContextSetLineWidth(c.context, widths[w]);
                    CGContextSetLineDash(c.context, 0, (CGFloat[]){on, periods[i] - on}, 2);
                    CGContextMoveToPoint(c.context, 1.25, 2.5);
                    CGContextAddLineToPoint(c.context, 30.5, slope ? 5.75 : 2.5);
                    CGContextStrokePath(c.context);
                    snprintf(name, sizeof(name), "%s-w%g-share%d-period%g", slope ? "slope" : "row",
                             widths[w], share, periods[i]);
                    canvas_line("fine", &c, name);
                    cg_canvas_free(&c);
                }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    cg_child("outline", "all", outline_all);
    cg_child("outline", "part", cut);
    cg_child("short", "all", shorter);
    cg_child("points", "all", points);
    cg_child("fine", "all", fine);
    return 0;
}
