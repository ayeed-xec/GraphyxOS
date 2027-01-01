// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How does a stroke of at most one pixel in width become bytes, and what is the outline of the
// stroke of a curve with a cusp or a loop?
//
// A stroke of width 1 is not the fill of its outline (coregraphics/stroke). The checks here change
// one thing at a time: the width, also just above 1, the slope, the place between pixels, the
// ends, what meets or crosses in one pixel, the matrix, the dash, and no anti-aliasing. All
// canvases are alpha-only and the colour is opaque unless the case says otherwise. The y axis
// points up, memory row 0 is the top. Rows that are all zero are not printed; every case ends with
// a line that says how many pixels are not zero and what all bytes add up to.

#include "../cg.h"

#define SIDE 20
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define DEGREE (M_PI / 180)

static struct cg_canvas canvas(size_t side)
{
    struct cg_canvas c = cg_canvas_alpha(side, side);
    CGContextSetGrayStrokeColor(c.context, 0, 1);
    CGContextSetLineWidth(c.context, 1);
    return c;
}

__attribute__((format(printf, 3, 4))) static void
print(const char *check, const struct cg_canvas *c, const char *fmt, ...)
{
    char name[160], text[2 * 64 + 1];
    unsigned pixels = 0;
    unsigned long sum = 0;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(name, sizeof(name), fmt, ap);
    va_end(ap);
    for (size_t y = 0; y < c->height; y++) {
        unsigned long before = sum;
        for (size_t x = 0; x < c->row; x++) {
            pixels += c->bytes[y * c->row + x] != 0;
            sum += c->bytes[y * c->row + x];
        }
        if (sum != before)
            probe_note(check, "case=%s row=%zu hex=%s", name, y,
                       cg_hex(text, c->bytes + y * c->row, c->row));
    }
    probe_note(check, "case=%s pixels=%u sum=%lu", name, pixels, sum);
}

static void line(CGContextRef context, double x0, double y0, double x1, double y1)
{
    CGContextMoveToPoint(context, x0, y0);
    CGContextAddLineToPoint(context, x1, y1);
}

// A line of `length` from (x,y) at `degrees` from the x axis, as a stroke of its own.
static void ray(CGContextRef context, double x, double y, double degrees, double length)
{
    CGContextBeginPath(context);
    line(context, x, y, x + length * cos(degrees * DEGREE), y + length * sin(degrees * DEGREE));
    CGContextStrokePath(context);
}

static void width(void)
{
    static const double widths[] = {0.001, 0.004, 0.01, 0.02,  0.1,   0.2,  0.25,
                                    0.3,   0.4,   0.5,  0.6,   0.7,   0.75, 0.8,
                                    0.9,   0.99,  1,    1.001, 1.004, 1.1,  1.5};
    struct cg_canvas c = canvas(SIDE);

    for (size_t i = 0; i < COUNT(widths); i++) {
        CGContextSetLineWidth(c.context, widths[i]);
        cg_canvas_clear(&c);
        CGContextBeginPath(c.context);
        line(c.context, 2, 2, 11, 8);
        CGContextStrokePath(c.context);
        print("width", &c, "slope-2/3-w%g", widths[i]);
        // Two level lines of their own, in the middle of a row and on an edge between two.
        cg_canvas_clear(&c);
        ray(c.context, 2, 4.5, 0, 3);
        ray(c.context, 7, 4, 0, 3);
        ray(c.context, 12, 4.3, 0, 3);
        print("width", &c, "level-at4.5-at4-at4.3-w%g", widths[i]);
    }
    cg_canvas_free(&c);
}

static void slope(void)
{
    static const double degrees[] = {0,  1,  5,  15,  30,  40,  44,  45,  46,  50,
                                     75, 89, 90, 110, 135, 160, 180, 215, 270, 320};
    struct cg_canvas c = canvas(SIDE);

    for (size_t i = 0; i < COUNT(degrees); i++) {
        cg_canvas_clear(&c);
        ray(c.context, 10, 10, degrees[i], 8);
        print("slope", &c, "from-10,10-length8-deg%g", degrees[i]);
    }
    for (size_t i = 0; i < COUNT(degrees); i += 3) {
        cg_canvas_clear(&c);
        ray(c.context, 10.3, 9.6, degrees[i], 8);
        print("slope", &c, "from-10.3,9.6-length8-deg%g", degrees[i]);
    }
    // The same line drawn from its other end.
    for (int back = 0; back < 2; back++) {
        cg_canvas_clear(&c);
        CGContextBeginPath(c.context);
        line(c.context, back ? 17.3 : 2.1, back ? 12.2 : 3.7, back ? 2.1 : 17.3, back ? 3.7 : 12.2);
        CGContextStrokePath(c.context);
        print("slope", &c, "2.1,3.7-to-17.3,12.2-%s", back ? "backwards" : "forwards");
    }
    cg_canvas_free(&c);
}

static void offset(void)
{
    struct cg_canvas c = canvas(SIDE);

    for (int i = 0; i <= 16; i++) {
        double d = i / 16.0;
        cg_canvas_clear(&c);
        ray(c.context, 2, 4 + d, 0, 2);  // level, alone in its stroke
        ray(c.context, 7 + d, 2, 90, 2); // upright
        CGContextBeginPath(c.context);   // level, with another line in the stroke
        line(c.context, 11, 4 + d, 13, 4 + d);
        line(c.context, 15, 4 + d, 17, 4 + d);
        CGContextStrokePath(c.context);
        CGContextBeginPath(c.context);
        line(c.context, 2, 9 + d, 14, 13 + d);
        CGContextStrokePath(c.context);
        print("offset", &c, "moved-by-%g", d);
    }
    cg_canvas_free(&c);
}

// Lines that are longer and longer and start inside a pixel, with each cap.
static void ends(void)
{
    static const double lengths[] = {0, 0.1, 0.25, 0.5, 0.75, 1, 1.5, 2.25};
    static const CGLineCap caps[] = {kCGLineCapButt, kCGLineCapRound, kCGLineCapSquare};
    static const char *const names[] = {"butt", "round", "square"};
    static const double widths[] = {1, 0.5};
    struct cg_canvas c = canvas(48);

    for (size_t w = 0; w < COUNT(widths); w++)
        for (size_t k = 0; k < COUNT(caps); k++) {
            cg_canvas_clear(&c);
            CGContextSetLineWidth(c.context, widths[w]);
            CGContextSetLineCap(c.context, caps[k]);
            for (size_t i = 0; i < COUNT(lengths); i++) {
                double x = 2.3 + 5 * (double)i;
                ray(c.context, x, 3.5, 0, lengths[i]);
                ray(c.context, x, 8.2, 0, lengths[i]);
                ray(c.context, x, 13.4, 30, lengths[i]);
                ray(c.context, x, 18.4, 70, lengths[i]);
            }
            print("ends", &c, "length-0,0.1,0.25,0.5,0.75,1,1.5,2.25-w%g-%s", widths[w], names[k]);
        }
    cg_canvas_free(&c);
}

// Two lines of length 7 that meet at (x,y): the first comes in at `in` degrees, the second
// leaves at `out`.
static void corner(CGContextRef context, double x, double y, double in, double out)
{
    CGContextMoveToPoint(context, x - 7 * cos(in * DEGREE), y - 7 * sin(in * DEGREE));
    CGContextAddLineToPoint(context, x, y);
    CGContextAddLineToPoint(context, x + 7 * cos(out * DEGREE), y + 7 * sin(out * DEGREE));
}

static void join(void)
{
    // Pairs of angles that stay below 45 degrees, pass it, and turn back.
    static const double pairs[][2] = {{10, 30},   {30, 10},   {40, 50},   {50, 40},   {30, 60},
                                      {60, 30},   {44, 46},   {0, 90},    {90, 0},    {130, 140},
                                      {140, 130}, {220, 230}, {230, 220}, {310, 320}, {320, 310},
                                      {30, 150},  {80, 260},  {20, 205}};
    static const struct {
        const char *name;
        CGLineJoin join;
    } joins[] = {{"round", kCGLineJoinRound}, {"bevel", kCGLineJoinBevel}};
    static const double places[][2] = {{10, 10}, {10.343, 9.657}, {9.9, 10.2}};
    struct cg_canvas c = canvas(SIDE);

    for (size_t i = 0; i < COUNT(pairs); i++)
        for (size_t p = 0; p < COUNT(places); p++) {
            if (p > 0 && i > 6)
                continue;
            cg_canvas_clear(&c);
            CGContextBeginPath(c.context);
            corner(c.context, places[p][0], places[p][1], pairs[i][0], pairs[i][1]);
            CGContextStrokePath(c.context);
            print("join", &c, "at%g,%g-in%g-out%g", places[p][0], places[p][1], pairs[i][0],
                  pairs[i][1]);
        }
    for (size_t i = 0; i < COUNT(joins); i++) {
        cg_canvas_clear(&c);
        CGContextSetLineJoin(c.context, joins[i].join);
        CGContextBeginPath(c.context);
        corner(c.context, 10.343, 9.657, 40, 50);
        CGContextStrokePath(c.context);
        print("join", &c, "at10.343,9.657-in40-out50-%s", joins[i].name);
    }
    CGContextSetLineJoin(c.context, kCGLineJoinMiter);
    // Closed shapes whose sides lie on the axes.
    for (int half = 0; half < 2; half++)
        for (int narrow = 0; narrow < 2; narrow++) {
            cg_canvas_clear(&c);
            CGContextStrokeRectWithWidth(
                c.context, CGRectMake(3 + half * 0.5, 4 + half * 0.5, 9, 6), narrow ? 0.5 : 1);
            print("join", &c, "rect-%g,%g,9,6-w%g", 3 + half * 0.5, 4 + half * 0.5,
                  narrow ? 0.5 : 1.0);
        }
    cg_canvas_free(&c);
}

// Two lines that share pixels, given in four ways.
static void meet(void)
{
    static const struct {
        const char *name;
        double a[4], b[4];
    } pairs[] = {{"cross", {3, 4, 16, 9}, {5, 15, 9, 2}},
                 {"cross-flat", {3, 4, 16, 9}, {3, 8, 16, 5}},
                 {"level-in-one-row", {3, 6.3, 16, 6.3}, {3, 6.7, 16, 6.7}},
                 {"end-to-end-in-one-pixel", {3, 6.2, 9.5, 8.1}, {9.5, 8.1, 16, 10}},
                 {"out-and-back", {3, 6.2, 16, 9.1}, {16, 9.1, 3, 6.2}}};
    static const char *const ways[] = {"one-subpath", "two-subpaths",
                                       "two-subpaths-second-backwards", "two-strokes"};
    static const double widths[] = {1, 0.5};

    for (size_t i = 0; i < COUNT(pairs); i++)
        for (int way = 0; way < 4; way++)
            for (size_t w = 0; w < COUNT(widths); w++)
                for (int alpha = 0; alpha < (w == 0 ? 2 : 1); alpha++) {
                    struct cg_canvas c = canvas(SIDE);
                    const double *a = pairs[i].a, *b = pairs[i].b;
                    CGContextSetLineWidth(c.context, widths[w]);
                    CGContextSetAlpha(c.context, alpha ? 0.5 : 1);
                    CGContextBeginPath(c.context);
                    line(c.context, a[0], a[1], a[2], a[3]);
                    if (way == 0) {
                        CGContextAddLineToPoint(c.context, b[0], b[1]);
                        CGContextAddLineToPoint(c.context, b[2], b[3]);
                    }
                    else if (way == 2)
                        line(c.context, b[2], b[3], b[0], b[1]);
                    else {
                        if (way == 3)
                            CGContextStrokePath(c.context);
                        line(c.context, b[0], b[1], b[2], b[3]);
                    }
                    CGContextStrokePath(c.context);
                    print("meet", &c, "%s-%s-w%g-alpha%g", pairs[i].name, ways[way], widths[w],
                          alpha ? 0.5 : 1.0);
                    cg_canvas_free(&c);
                }
    // Three subpaths through one pixel.
    struct cg_canvas c = canvas(SIDE);
    CGContextBeginPath(c.context);
    line(c.context, 3, 4, 16, 9);
    line(c.context, 5, 15, 9, 2);
    line(c.context, 3, 8, 16, 5);
    CGContextStrokePath(c.context);
    print("meet", &c, "three-subpaths-w1");
    cg_canvas_free(&c);
}

static void aliased(void)
{
    static const double widths[] = {1, 0.3, 0.01, 1.01};
    static const double degrees[] = {0, 20, 45, 60, 90, 200};
    struct cg_canvas c = canvas(SIDE);

    CGContextSetShouldAntialias(c.context, false);
    for (size_t w = 0; w < COUNT(widths); w++)
        for (size_t i = 0; i < COUNT(degrees); i++) {
            cg_canvas_clear(&c);
            CGContextSetLineWidth(c.context, widths[w]);
            ray(c.context, 10.3, 10.3, degrees[i], 7.4);
            print("aliased", &c, "from-10.3,10.3-length7.4-deg%g-w%g", degrees[i], widths[w]);
        }
    CGContextSetLineWidth(c.context, 1);
    cg_canvas_clear(&c);
    for (int i = 0; i < 4; i++) {
        ray(c.context, 2, 3 * i + 2 + i / 4.0, 0, 5);
        ray(c.context, 9 + 3 * i + i / 4.0, 2, 90, 5);
    }
    print("aliased", &c, "level-and-upright-at-0,0.25,0.5,0.75-w1");
    cg_canvas_clear(&c);
    for (int i = 0; i < 4; i++)
        ray(c.context, 2.4, 3 * i + 2.5, 0, 0.3 + 0.4 * i);
    print("aliased", &c, "from-2.4-length-0.3,0.7,1.1,1.5-w1");
    cg_canvas_clear(&c);
    CGContextStrokeEllipseInRect(c.context, CGRectMake(3, 3, 13, 13));
    print("aliased", &c, "circle-3,3,13,13-w1");
    cg_canvas_free(&c);
}

// The width in pixels is at most 1 in both directions, in one, or in none.
static void matrix(void)
{
    static const struct {
        const char *name;
        CGAffineTransform m;
        double width;
    } cases[] = {{"scale-0.1-w10", {0.1, 0, 0, 0.1, 0, 0}, 10},
                 {"scale-0.1-w10.1", {0.1, 0, 0, 0.1, 0, 0}, 10.1},
                 {"scale-2-w0.5", {2, 0, 0, 2, 0, 0}, 0.5},
                 {"scale-2-w0.3", {2, 0, 0, 2, 0, 0}, 0.3},
                 {"scale-1,0.25-w1", {1, 0, 0, 0.25, 0, 0}, 1},
                 {"scale-1,0.25-w2", {1, 0, 0, 0.25, 0, 0}, 2},
                 {"scale-1,0.25-w4", {1, 0, 0, 0.25, 0, 0}, 4},
                 {"scale-2,0.5-w1", {2, 0, 0, 0.5, 0, 0}, 1},
                 {"turned-by-3-4-5-w1", {0.6, 0.8, -0.8, 0.6, 0, 0}, 1},
                 {"skew-0.5-w0.7", {1, 0, 0.5, 1, 0, 0}, 0.7},
                 {"flip-w1", {1, 0, 0, -1, 0, 0}, 1}};
    static const CGPoint ends_of[][2] = {
        {{2, 3}, {17, 3}}, {{2.5, 5}, {2.5, 17}}, {{5, 6}, {17, 13}}};
    struct cg_canvas c = canvas(SIDE);

    for (size_t i = 0; i < COUNT(cases); i++) {
        // The path is in pixels; only the pen is mapped.
        CGAffineTransform back = CGAffineTransformInvert(cases[i].m);
        cg_canvas_clear(&c);
        CGContextSaveGState(c.context);
        CGContextConcatCTM(c.context, cases[i].m);
        CGContextSetLineWidth(c.context, cases[i].width);
        for (size_t k = 0; k < COUNT(ends_of); k++) {
            CGPoint p = CGPointApplyAffineTransform(ends_of[k][0], back);
            CGPoint q = CGPointApplyAffineTransform(ends_of[k][1], back);
            CGContextBeginPath(c.context);
            line(c.context, p.x, p.y, q.x, q.y);
            CGContextStrokePath(c.context);
        }
        CGContextRestoreGState(c.context);
        print("matrix", &c, "%s", cases[i].name);
    }
    cg_canvas_free(&c);
}

static void dash(void)
{
    static const struct {
        const char *name;
        CGFloat lengths[2];
        CGLineCap cap;
    } cases[] = {
        {"1-1-butt", {1, 1}, kCGLineCapButt},   {"0.5-0.5-butt", {0.5, 0.5}, kCGLineCapButt},
        {"0-2-round", {0, 2}, kCGLineCapRound}, {"0-2-square", {0, 2}, kCGLineCapSquare},
        {"2-3-round", {2, 3}, kCGLineCapRound}, {"0.01-0.01-butt", {0.01, 0.01}, kCGLineCapButt}};
    struct cg_canvas c = canvas(SIDE);

    for (size_t i = 0; i < COUNT(cases); i++) {
        cg_canvas_clear(&c);
        CGContextSetLineCap(c.context, cases[i].cap);
        CGContextSetLineDash(c.context, 0, cases[i].lengths, 2);
        ray(c.context, 2.25, 3.5, 0, 14);
        ray(c.context, 2.25, 6.5, 35, 14);
        print("dash", &c, "%s-w1", cases[i].name);
    }
    cg_canvas_free(&c);
}

// Where a flat line turns into a steep one, as at 45 degrees on a circle. Each case is printed for
// the two lines in one subpath, as two subpaths, and each alone: their sum is then known.
static void turn(void)
{
    static const struct {
        const char *name;
        double in, out; // degrees
    } turns[] = {{"flat40-steep50", 40, 50},     {"steep50-flat40", 50, 40},
                 {"flat44-steep46", 44, 46},     {"flat40-diagonal45", 40, 45},
                 {"diagonal45-steep50", 45, 50}, {"flat140-steep130", 140, 130},
                 {"flat20-steep70", 20, 70},     {"flat30-flat40", 30, 40}};
    static const char *const ways[] = {"one-subpath", "two-subpaths", "first", "second"};
    static const double places[] = {0, 0.25, 0.5, 0.75};
    struct cg_canvas c = canvas(12);

    for (size_t i = 0; i < COUNT(turns); i++)
        for (size_t k = 0; k < COUNT(places) * COUNT(places); k++) {
            // All sixteen places for the first turn, and four on a slanted line for the others.
            double x = 6 + places[k % 4], y = 6 + places[k / 4];
            if (i > 0 && k % 4 != (k / 4 * 3 + 1) % 4)
                continue;
            for (int way = 0; way < 4; way++) {
                double x0 = x - 3.3 * cos(turns[i].in * DEGREE);
                double y0 = y - 3.3 * sin(turns[i].in * DEGREE);
                double x1 = x + 3.3 * cos(turns[i].out * DEGREE);
                double y1 = y + 3.3 * sin(turns[i].out * DEGREE);
                cg_canvas_clear(&c);
                CGContextBeginPath(c.context);
                if (way != 3)
                    line(c.context, x0, y0, x, y);
                if (way == 0)
                    CGContextAddLineToPoint(c.context, x1, y1);
                else if (way != 2)
                    line(c.context, x, y, x1, y1);
                CGContextStrokePath(c.context);
                print("turn", &c, "%s-at%g,%g-%s", turns[i].name, x, y, ways[way]);
            }
        }
    cg_canvas_free(&c);
}

// Lines much shorter than a pixel, as a flattened circle has: one straight line, or a bend from 20
// to 70 degrees, cut into more and more parts of the same length. The pixels differ only by what
// each part adds.
static void parts(void)
{
    static const int counts[] = {1, 2, 3, 4, 8, 16};
    struct cg_canvas c = canvas(12);

    for (int bend = 0; bend < 2; bend++)
        for (size_t i = 0; i < COUNT(counts); i++)
            for (int moved = 0; moved < 2; moved++) {
                int n = counts[i];
                double x = moved ? 2.37 : 2, y = moved ? 3.21 : 3, length = bend ? 6 : 7;
                cg_canvas_clear(&c);
                CGContextBeginPath(c.context);
                CGContextMoveToPoint(c.context, x, y);
                for (int k = 0; k < n; k++) {
                    double degrees = bend ? 20 + 50 * (k + 0.5) / n : 30;
                    x += length / n * cos(degrees * DEGREE);
                    y += length / n * sin(degrees * DEGREE);
                    CGContextAddLineToPoint(c.context, x, y);
                }
                CGContextStrokePath(c.context);
                print("parts", &c, "%s-%s-in%d", bend ? "bend20-70" : "straight30",
                      moved ? "from2.37,3.21" : "from2,3", n);
            }
    cg_canvas_free(&c);
}

// The eighths of a circle around 45 degrees as lines that the caller cuts, so that it is known
// where each one ends: from 25 to 65 degrees about (1,1), in steps that end at 45 or pass it.
static void arc(void)
{
    static const double radii[] = {3, 5.3, 8};
    static const int counts[] = {2, 3, 4, 5, 8};
    struct cg_canvas c = canvas(12);

    for (size_t i = 0; i < COUNT(radii); i++)
        for (size_t k = 0; k < COUNT(counts); k++) {
            cg_canvas_clear(&c);
            CGContextBeginPath(c.context);
            for (int j = 0; j <= counts[k]; j++) {
                double degrees = 25 + 40.0 * j / counts[k];
                double x = 1 + radii[i] * cos(degrees * DEGREE);
                double y = 1 + radii[i] * sin(degrees * DEGREE);
                if (j == 0)
                    CGContextMoveToPoint(c.context, x, y);
                else
                    CGContextAddLineToPoint(c.context, x, y);
            }
            CGContextStrokePath(c.context);
            print("arc", &c, "r%g-deg25-65-in%d", radii[i], counts[k]);
        }
    cg_canvas_free(&c);
}

static void curve(void)
{
    static const double radii[] = {0.5, 1, 2, 3, 5.3, 8};
    struct cg_canvas c = canvas(SIDE);

    for (size_t i = 0; i < COUNT(radii); i++)
        for (int moved = 0; moved < 2; moved++) {
            double r = radii[i], at = moved ? 10.27 : 10;
            cg_canvas_clear(&c);
            CGContextStrokeEllipseInRect(c.context, CGRectMake(at - r, at - r, 2 * r, 2 * r));
            print("curve", &c, "circle-r%g-about-%g,%g-w1", r, at, at);
        }
    // One quarter alone, in both directions: what is added where it passes 45 degrees?
    for (int back = 0; back < 2; back++) {
        const double k = 8 * 0.5522847498;
        cg_canvas_clear(&c);
        CGContextBeginPath(c.context);
        CGContextMoveToPoint(c.context, back ? 2 : 10, back ? 10 : 2);
        if (back)
            CGContextAddCurveToPoint(c.context, 2 + k, 10, 10, 2 + k, 10, 2);
        else
            CGContextAddCurveToPoint(c.context, 10, 2 + k, 2 + k, 10, 2, 10);
        CGContextStrokePath(c.context);
        print("curve", &c, "quarter-10,2-and-2,10-%s-w1", back ? "backwards" : "forwards");
    }
    if (__builtin_available(macOS 10.9, *)) {
        CGPathRef path = CGPathCreateWithRoundedRect(CGRectMake(2.5, 3.5, 14, 12), 4, 4, NULL);
        cg_canvas_clear(&c);
        CGContextAddPath(c.context, path);
        CGContextStrokePath(c.context);
        print("curve", &c, "rounded-rect-2.5,3.5,14,12-r4-w1");
        CGPathRelease(path);
    }
    cg_canvas_free(&c);
}

// ---- the stroke of a curve with a cusp or a loop ----

struct walk {
    const char *name;
    long index, limit;
};

static void visit(void *info, const CGPathElement *element)
{
    static const char *const names[] = {"move", "line", "quad", "cubic", "close"};
    static const int counts[] = {1, 1, 2, 3, 0};
    struct walk *walk = info;
    long i = walk->index++;
    int type = (int)element->type;
    char a[256], b[256], c[256];

    if (i >= walk->limit)
        return;
    if (type < 0 || type > 4 || counts[type] == 0)
        probe_note("cusp", "case=%s i=%ld type=%s", walk->name, i, type == 4 ? "close" : "unknown");
    else if (counts[type] == 1)
        probe_note("cusp", "case=%s i=%ld type=%s p0=%s", walk->name, i, names[type],
                   cg_point(a, element->points[0]));
    else if (counts[type] == 2)
        probe_note("cusp", "case=%s i=%ld type=%s p0=%s p1=%s", walk->name, i, names[type],
                   cg_point(a, element->points[0]), cg_point(b, element->points[1]));
    else
        probe_note("cusp", "case=%s i=%ld type=%s p0=%s p1=%s p2=%s", walk->name, i, names[type],
                   cg_point(a, element->points[0]), cg_point(b, element->points[1]),
                   cg_point(c, element->points[2]));
}

static double cusp_reach, cusp_lift, cusp_width;
static CGLineJoin cusp_join;
static char cusp_name[96];

// From (4,4) to (20,4); the handles end at (12+reach,20) and (12-reach,20+lift). Without the lift
// the curve bends once below a reach of 8, has a cusp at 8 and a loop above it.
static void cusp_body(void)
{
    struct cg_canvas c = canvas(24);
    struct walk walk = {cusp_name, 0, 60};
    CGMutablePathRef path = CGPathCreateMutable();
    CGPathRef stroked;

    CGPathMoveToPoint(path, NULL, 4, 4);
    CGPathAddCurveToPoint(path, NULL, 12 + cusp_reach, 20, 12 - cusp_reach, 20 + cusp_lift, 20, 4);
    stroked = CGPathCreateCopyByStrokingPath(path, NULL, cusp_width, kCGLineCapButt, cusp_join, 10);
    if (stroked == NULL)
        probe_note("cusp", "case=%s path=null", cusp_name);
    else {
        CGPathApply(stroked, &walk, visit);
        probe_note("cusp", "case=%s elements=%ld", cusp_name, walk.index);
        CGPathRelease(stroked);
    }
    CGContextSetLineWidth(c.context, cusp_width);
    CGContextSetLineJoin(c.context, cusp_join);
    CGContextAddPath(c.context, path);
    CGContextStrokePath(c.context);
    print("cusp", &c, "%s", cusp_name);
    CGPathRelease(path);
    cg_canvas_free(&c);
}

static void cusp_case(double reach, double lift, double w, CGLineJoin join_of, const char *name)
{
    cusp_reach = reach;
    cusp_lift = lift;
    cusp_width = w;
    cusp_join = join_of;
    snprintf(cusp_name, sizeof(cusp_name), "reach%g-lift%g-w%g-%s", reach, lift, w, name);
    cg_child("cusp", cusp_name, cusp_body);
}

static void cusp(void)
{
    static const double reaches[] = {4, 6, 7, 7.5, 7.9, 7.99, 8, 8.01, 8.1, 8.5, 9, 10, 14};

    for (size_t i = 0; i < COUNT(reaches); i++)
        cusp_case(reaches[i], 0, 3, kCGLineJoinMiter, "miter");
    cusp_case(8, 0, 3, kCGLineJoinRound, "round");
    cusp_case(8, 0, 0.5, kCGLineJoinMiter, "miter");
    cusp_case(8, 0, 6, kCGLineJoinMiter, "miter");
    cusp_case(7.9, 0, 6, kCGLineJoinMiter, "miter");
    cusp_case(8, 2, 3, kCGLineJoinMiter, "miter");
    cusp_case(9, 2, 3, kCGLineJoinMiter, "miter");
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    cg_child("width", "all", width);
    cg_child("slope", "all", slope);
    cg_child("offset", "all", offset);
    cg_child("ends", "all", ends);
    cg_child("join", "all", join);
    cg_child("meet", "all", meet);
    cg_child("aliased", "all", aliased);
    cg_child("matrix", "all", matrix);
    cg_child("dash", "all", dash);
    cg_child("turn", "all", turn);
    cg_child("parts", "all", parts);
    cg_child("arc", "all", arc);
    cg_child("curve", "all", curve);
    cusp();
    return 0;
}
