// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Which bytes does a fill store? Coverage against the fractional position of an edge,
// the rounding of coverage and of coverage times alpha, what overlapping and abutting
// shapes of one path add up to, the two fill rules, the rule without anti-aliasing,
// and the quantisation of a colour component to a byte.
//
// Single bytes are printed in decimal; rows are printed in hexadecimal, top row first.
// The context's y axis points up: on a canvas H rows high the pixel that covers
// y = n .. n+1 is memory row H-1-n. Every single-byte line names the memory pixel as
// px=<column>,<row-from-top>.

#include "../cg.h"

static struct cg_canvas canvas(size_t width, size_t height)
{
    struct cg_canvas c = cg_canvas_alpha(width, height);
    CGContextSetGrayFillColor(c.context, 0, 1);
    CGContextSetGrayStrokeColor(c.context, 0, 1);
    return c;
}

static unsigned at(const struct cg_canvas *c, size_t column, size_t row)
{
    return c->bytes[row * c->row + column * c->pixel];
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

// A rect 3 wide whose left edge is at 2 + offset: the left edge pixel is column 2 and
// the right edge pixel is column 5 of the middle row of an 8x3 canvas.
static void edge_x(struct cg_canvas *c, double offset, unsigned *left, unsigned *right)
{
    cg_canvas_clear(c);
    CGContextFillRect(c->context, CGRectMake(2 + offset, 1, 3, 1));
    *left = at(c, 2, 1);
    *right = at(c, 5, 1);
}

// The same upward on a 3x8 canvas: the rect covers y = 1 + offset .. 4 + offset, so the
// bottom edge pixel is memory row 6 and the top edge pixel is memory row 3.
static void edge_y(struct cg_canvas *c, double offset, unsigned *bottom, unsigned *top)
{
    cg_canvas_clear(c);
    CGContextFillRect(c->context, CGRectMake(1, 1 + offset, 1, 3));
    *bottom = at(c, 1, 6);
    *top = at(c, 1, 3);
}

static void sweep(const char *check, const char *prefix, bool vertical, bool antialias,
                  bool changes_only)
{
    struct cg_canvas c = vertical ? canvas(3, 8) : canvas(8, 3);
    unsigned last_a = 256, last_b = 256;

    CGContextSetShouldAntialias(c.context, antialias);
    for (int k = 0; k <= 256; k++) {
        unsigned a, b;
        if (vertical)
            edge_y(&c, k / 256.0, &a, &b);
        else
            edge_x(&c, k / 256.0, &a, &b);
        if (changes_only && a == last_a && b == last_b)
            continue;
        last_a = a;
        last_b = b;
        if (vertical)
            probe_note(check, "case=%sk%d bottom=%u top=%u px-bottom=1,6 px-top=1,3", prefix, k, a,
                       b);
        else
            probe_note(check, "case=%sk%d left=%u right=%u px-left=2,1 px-right=5,1", prefix, k, a,
                       b);
    }
    cg_canvas_free(&c);
}

// Steps of 1/4096 of a pixel around one half, one quarter and 1/255: how finely is
// the position of an edge kept?
static void sweep_fine(void)
{
    static const struct {
        const char *name;
        double base;
    } around[] = {{"half", 0.5}, {"quarter", 0.25}, {"one255th", 1.0 / 255.0}};
    struct cg_canvas c = canvas(8, 3);

    for (size_t i = 0; i < sizeof(around) / sizeof(around[0]); i++) {
        for (int j = -16; j <= 16; j++) {
            char text[32];
            unsigned left, right;
            double offset = around[i].base + j / 4096.0;
            edge_x(&c, offset, &left, &right);
            probe_note("sweep-fine",
                       "case=%s-j%d offset=%s left=%u right=%u px-left=2,1 px-right=5,1",
                       around[i].name, j, cg_num(text, offset), left, right);
        }
    }
    cg_canvas_free(&c);
}

static void sweep_width(void)
{
    struct cg_canvas c = canvas(8, 3);

    // A rect from x = 2.25, k/64 wide and one row high.
    for (int k = 0; k <= 128; k++) {
        cg_canvas_clear(&c);
        CGContextFillRect(c.context, CGRectMake(2.25, 1, k / 64.0, 1));
        probe_note("sweep-width", "case=x2.25-w%d col2=%u col3=%u col4=%u px=2..4,1", k,
                   at(&c, 2, 1), at(&c, 3, 1), at(&c, 4, 1));
    }
    // A rect k/16 wide and j/16 high in the lower left corner of one pixel.
    for (int k = 0; k <= 16; k++) {
        for (int j = 0; j <= 16; j++) {
            cg_canvas_clear(&c);
            CGContextFillRect(c.context, CGRectMake(2, 1, k / 16.0, j / 16.0));
            probe_note("sweep-width", "case=w%dh%d byte=%u px=2,1", k, j, at(&c, 2, 1));
        }
    }
    cg_canvas_free(&c);
}

static void triangle(CGContextRef context, double x0, double y0, double x1, double y1, double x2,
                     double y2)
{
    CGContextBeginPath(context);
    CGContextMoveToPoint(context, x0, y0);
    CGContextAddLineToPoint(context, x1, y1);
    CGContextAddLineToPoint(context, x2, y2);
    CGContextClosePath(context);
}

static void diagonal(void)
{
    struct cg_canvas c = canvas(8, 8);
    struct cg_canvas d = canvas(8, 8);

    triangle(c.context, 0, 0, 8, 0, 0, 8);
    CGContextFillPath(c.context);
    rows("diagonal", &c, "lower-left");

    cg_canvas_clear(&c);
    triangle(c.context, 0, 0, 8, 0, 8, 8);
    CGContextFillPath(c.context);
    rows("diagonal", &c, "lower-right");

    cg_canvas_clear(&c);
    triangle(c.context, 0, 0, 8, 7.5, 8, 8);
    CGContextFillPath(c.context);
    rows("diagonal", &c, "sliver");

    cg_canvas_clear(&c);
    triangle(c.context, 0.3, 0.7, 7.6, 1.9, 3.2, 7.4);
    CGContextFillPath(c.context);
    rows("diagonal", &c, "fractional-counterclockwise");

    triangle(d.context, 0.3, 0.7, 3.2, 7.4, 7.6, 1.9);
    CGContextFillPath(d.context);
    rows("diagonal", &d, "fractional-clockwise");
    probe_note("diagonal", "case=fractional-both-directions equal=%d", same(&c, &d));

    cg_canvas_free(&c);
    cg_canvas_free(&d);
}

// The rect in the opposite direction to CGContextAddRect, which goes from the corner
// with the smallest x and y towards larger x first.
static void add_reversed(CGContextRef context, double x, double y, double w, double h)
{
    CGContextMoveToPoint(context, x, y);
    CGContextAddLineToPoint(context, x, y + h);
    CGContextAddLineToPoint(context, x + w, y + h);
    CGContextAddLineToPoint(context, x + w, y);
    CGContextClosePath(context);
}

static void overlap(void)
{
    struct cg_canvas c = canvas(8, 3);
    CGRect left = CGRectMake(2, 1, 0.5, 1);
    CGRect right = CGRectMake(2.5, 1, 0.5, 1);

    for (int even_odd = 0; even_odd <= 1; even_odd++) {
        const char *rule = even_odd ? "even-odd" : "winding";

        cg_canvas_clear(&c);
        CGContextAddRect(c.context, left);
        if (even_odd)
            CGContextEOFillPath(c.context);
        else
            CGContextFillPath(c.context);
        probe_note("overlap", "case=one-half-%s byte=%u px=2,1", rule, at(&c, 2, 1));

        cg_canvas_clear(&c);
        CGContextAddRect(c.context, left);
        CGContextAddRect(c.context, left);
        if (even_odd)
            CGContextEOFillPath(c.context);
        else
            CGContextFillPath(c.context);
        probe_note("overlap", "case=same-half-twice-%s byte=%u px=2,1", rule, at(&c, 2, 1));

        cg_canvas_clear(&c);
        CGContextAddRect(c.context, left);
        add_reversed(c.context, 2, 1, 0.5, 1);
        if (even_odd)
            CGContextEOFillPath(c.context);
        else
            CGContextFillPath(c.context);
        probe_note("overlap", "case=same-half-reversed-%s byte=%u px=2,1", rule, at(&c, 2, 1));

        cg_canvas_clear(&c);
        CGContextAddRect(c.context, left);
        CGContextAddRect(c.context, right);
        if (even_odd)
            CGContextEOFillPath(c.context);
        else
            CGContextFillPath(c.context);
        probe_note("overlap", "case=abutting-halves-one-path-%s byte=%u px=2,1", rule,
                   at(&c, 2, 1));

        cg_canvas_clear(&c);
        CGContextAddRect(c.context, CGRectMake(2, 1, 0.3, 1));
        CGContextAddRect(c.context, CGRectMake(2.3, 1, 0.7, 1));
        if (even_odd)
            CGContextEOFillPath(c.context);
        else
            CGContextFillPath(c.context);
        probe_note("overlap", "case=abutting-at-2.3-one-path-%s byte=%u px=2,1", rule,
                   at(&c, 2, 1));
    }

    cg_canvas_clear(&c);
    CGContextFillRect(c.context, left);
    CGContextFillRect(c.context, right);
    probe_note("overlap", "case=abutting-halves-two-fills byte=%u px=2,1", at(&c, 2, 1));

    cg_canvas_clear(&c);
    CGContextFillRect(c.context, left);
    CGContextFillRect(c.context, left);
    probe_note("overlap", "case=same-half-two-fills byte=%u px=2,1", at(&c, 2, 1));

    cg_canvas_clear(&c);
    CGContextFillRect(c.context, CGRectMake(2, 1, 0.3, 1));
    CGContextFillRect(c.context, CGRectMake(2.3, 1, 0.7, 1));
    probe_note("overlap", "case=abutting-at-2.3-two-fills byte=%u px=2,1", at(&c, 2, 1));

    cg_canvas_free(&c);
}

static void add_star(CGContextRef context)
{
    for (int i = 0; i < 5; i++) {
        double angle = M_PI / 2 + i * 4 * M_PI / 5;
        double x = 12 + 10 * cos(angle), y = 12 + 10 * sin(angle);
        if (i == 0)
            CGContextMoveToPoint(context, x, y);
        else
            CGContextAddLineToPoint(context, x, y);
    }
    CGContextClosePath(context);
}

static void rule(void)
{
    static const char *const shapes[] = {"star", "squares-same-direction",
                                         "squares-opposite-direction"};
    struct cg_canvas c = canvas(24, 24);

    for (int shape = 0; shape < 3; shape++) {
        for (int even_odd = 0; even_odd <= 1; even_odd++) {
            cg_canvas_clear(&c);
            if (shape == 0) {
                add_star(c.context);
            }
            else {
                CGContextAddRect(c.context, CGRectMake(3, 3, 18, 18));
                if (shape == 1)
                    CGContextAddRect(c.context, CGRectMake(8, 8, 8, 8));
                else
                    add_reversed(c.context, 8, 8, 8, 8);
            }
            if (even_odd)
                CGContextEOFillPath(c.context);
            else
                CGContextFillPath(c.context);
            rows("rule", &c, "%s-%s", shapes[shape], even_odd ? "even-odd" : "winding");
        }
    }
    cg_canvas_free(&c);
}

static void aliased(void)
{
    // Only the offsets at which a byte changes are printed.
    sweep("aliased", "x-", false, false, true);
    sweep("aliased", "y-", true, false, true);

    struct cg_canvas c = canvas(8, 8);
    CGContextSetShouldAntialias(c.context, false);
    triangle(c.context, 0, 0, 8, 0, 0, 8);
    CGContextFillPath(c.context);
    rows("aliased", &c, "triangle-lower-left");
    cg_canvas_clear(&c);
    triangle(c.context, 0.3, 0.7, 7.6, 1.9, 3.2, 7.4);
    CGContextFillPath(c.context);
    rows("aliased", &c, "triangle-fractional");
    cg_canvas_clear(&c);
    CGContextSetAlpha(c.context, 0.5);
    CGContextFillRect(c.context, CGRectMake(1.25, 1.25, 4.5, 4.5));
    rows("aliased", &c, "rect-1.25-to-5.75-alpha-half");
    cg_canvas_free(&c);

    c = canvas(16, 16);
    CGContextSetShouldAntialias(c.context, false);
    CGContextFillEllipseInRect(c.context, CGRectMake(4.5, 4.5, 7, 7));
    rows("aliased", &c, "circle-r3.5");
    cg_canvas_free(&c);

    c = canvas(16, 16);
    CGContextSetAllowsAntialiasing(c.context, false);
    CGContextSetShouldAntialias(c.context, true);
    CGContextFillEllipseInRect(c.context, CGRectMake(4.5, 4.5, 7, 7));
    rows("aliased", &c, "circle-r3.5-allows-false-should-true");
    cg_canvas_free(&c);

    c = canvas(16, 16);
    CGContextSetAllowsAntialiasing(c.context, true);
    CGContextSetShouldAntialias(c.context, true);
    CGContextFillEllipseInRect(c.context, CGRectMake(4.5, 4.5, 7, 7));
    rows("aliased", &c, "circle-r3.5-allows-true-should-true");
    cg_canvas_free(&c);
}

static void circle(void)
{
    static const double radii[] = {0.5, 1, 2.5, 6};
    static const double flatness[] = {0.01, 1, 10, 100};
    struct cg_canvas c = canvas(16, 16);
    struct cg_canvas d = canvas(16, 16);

    for (size_t i = 0; i < sizeof(radii) / sizeof(radii[0]); i++) {
        for (int on_centre = 0; on_centre <= 1; on_centre++) {
            double r = radii[i], centre = on_centre ? 8.5 : 8;
            cg_canvas_clear(&c);
            CGContextFillEllipseInRect(c.context, CGRectMake(centre - r, centre - r, 2 * r, 2 * r));
            rows("circle", &c, "r%g-centre-%g", r, centre);
        }
    }

    // Does the flatness change a fill? `d` holds radius 6 with nothing set.
    CGContextFillEllipseInRect(d.context, CGRectMake(2, 2, 12, 12));
    for (size_t i = 0; i < sizeof(flatness) / sizeof(flatness[0]); i++) {
        cg_canvas_clear(&c);
        CGContextSetFlatness(c.context, flatness[i]);
        CGContextFillEllipseInRect(c.context, CGRectMake(2, 2, 12, 12));
        probe_note("circle", "case=r6-flatness-%g equal-to-default=%d", flatness[i], same(&c, &d));
        if (flatness[i] == 100)
            rows("circle", &c, "r6-flatness-%g", flatness[i]);
        // The same through a path instead of CGContextFillEllipseInRect.
        cg_canvas_clear(&c);
        CGContextAddEllipseInRect(c.context, CGRectMake(2, 2, 12, 12));
        CGContextFillPath(c.context);
        probe_note("circle", "case=r6-flatness-%g-as-path equal-to-default=%d", flatness[i],
                   same(&c, &d));
        if (flatness[i] == 100)
            rows("circle", &c, "r6-flatness-%g-as-path", flatness[i]);
    }
    cg_canvas_free(&c);
    cg_canvas_free(&d);
}

static int special;
static const char *const special_names[] = {
    "zero-width", "zero-height", "negative-size", "null",     "infinite",
    "nan-x",      "nan-width",   "far-1e6",       "far-1e15", "huge",
    "huge-1e15",  "inf-width",   "negative-zero"};

// Rects that are empty, inverted, not finite or absurdly large, each in a child.
static void special_rect(void)
{
    struct cg_canvas c = canvas(8, 3);
    CGRect r = CGRectMake(2, 1, 1, 1);

    switch (special) {
    case 0:
        r = CGRectMake(2, 1, 0, 1);
        break;
    case 1:
        r = CGRectMake(2, 1, 3, 0);
        break;
    case 2:
        r = CGRectMake(5, 2, -3, -1);
        break;
    case 3:
        r = CGRectNull;
        break;
    case 4:
        r = CGRectInfinite;
        break;
    case 5:
        r = CGRectMake((double)NAN, 1, 1, 1);
        break;
    case 6:
        r = CGRectMake(2, 1, (double)NAN, 1);
        break;
    case 7:
        r = CGRectMake(1e6, 1e6, 10, 10);
        break;
    case 8:
        r = CGRectMake(1e15, 1e15, 10, 10);
        break;
    case 9:
        r = CGRectMake(-1e9, -1e9, 2e9, 2e9);
        break;
    case 10:
        r = CGRectMake(-1e15, -1e15, 2e15, 2e15);
        break;
    case 11:
        r = CGRectMake(2, 1, (double)INFINITY, 1);
        break;
    default:
        r = CGRectMake(2, 1, -0.0, 1);
        break;
    }
    CGContextFillRect(c.context, r);
    rows("tiny", &c, "%s", special_names[special]);
    cg_canvas_free(&c);
}

static void tiny(void)
{
    static const double places[][2] = {{0, 0},       {0.5, 0.5}, {0.25, 0.75},
                                       {0.47, 0.47}, {0.9, 0.1}, {15.0 / 16, 15.0 / 16}};
    static const double sizes[] = {16, 64, 256, 1024};
    static const double columns[] = {0, 0.25, 0.5, 0.75, 1023.0 / 1024};
    struct cg_canvas c = canvas(8, 3);

    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        for (size_t p = 0; p < sizeof(places) / sizeof(places[0]); p++) {
            cg_canvas_clear(&c);
            CGContextFillRect(c.context, CGRectMake(2 + places[p][0], 1 + places[p][1],
                                                    1 / sizes[s], 1 / sizes[s]));
            probe_note("tiny", "case=square-1/%g-at-%g,%g byte=%u px=2,1", sizes[s], places[p][0],
                       places[p][1], at(&c, 2, 1));
        }
    }
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        for (size_t p = 0; p < sizeof(columns) / sizeof(columns[0]); p++) {
            cg_canvas_clear(&c);
            CGContextFillRect(c.context, CGRectMake(2 + columns[p], 1, 1 / sizes[s], 1));
            probe_note("tiny", "case=column-1/%g-wide-at-%g byte=%u px=2,1", sizes[s], columns[p],
                       at(&c, 2, 1));
        }
    }
    // Many thin columns side by side, in one path and as separate fills: do they add up?
    cg_canvas_clear(&c);
    for (int i = 0; i < 64; i++)
        CGContextAddRect(c.context, CGRectMake(2 + i / 64.0, 1, 1 / 64.0, 1));
    CGContextFillPath(c.context);
    probe_note("tiny", "case=64-columns-one-path byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_clear(&c);
    for (int i = 0; i < 64; i++)
        CGContextFillRect(c.context, CGRectMake(2 + i / 64.0, 1, 1 / 64.0, 1));
    probe_note("tiny", "case=64-columns-separate-fills byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_free(&c);

    for (special = 0; special < (int)(sizeof(special_names) / sizeof(special_names[0])); special++)
        cg_child("tiny", special_names[special], special_rect);
}

static void alpha(void)
{
    struct cg_canvas c = canvas(8, 3);
    uint8_t line[16];
    char text[33];

    // Half coverage times alpha a/255, the alpha given by the colour or by the context.
    for (int a = 0; a <= 255; a++) {
        unsigned by_colour, by_context;
        cg_canvas_clear(&c);
        CGContextSetAlpha(c.context, 1);
        CGContextSetGrayFillColor(c.context, 0, a / 255.0);
        CGContextFillRect(c.context, CGRectMake(2, 1, 0.5, 1));
        by_colour = at(&c, 2, 1);
        cg_canvas_clear(&c);
        CGContextSetAlpha(c.context, a / 255.0);
        CGContextSetGrayFillColor(c.context, 0, 1);
        CGContextFillRect(c.context, CGRectMake(2, 1, 0.5, 1));
        by_context = at(&c, 2, 1);
        probe_note("alpha", "case=half-a%d colour-alpha=%u context-alpha=%u px=2,1", a, by_colour,
                   by_context);
    }
    // Full coverage, context alpha k/255 times colour alpha j/255 for j = 0, 17, .. 255.
    for (int k = 0; k <= 255; k += 17) {
        for (int j = 0; j <= 255; j += 17) {
            cg_canvas_clear(&c);
            CGContextSetAlpha(c.context, k / 255.0);
            CGContextSetGrayFillColor(c.context, 0, j / 255.0);
            CGContextFillRect(c.context, CGRectMake(2, 1, 1, 1));
            line[j / 17] = (uint8_t)at(&c, 2, 1);
        }
        probe_note("alpha", "case=full-k%d j=0,17,34,..,255 hex=%s px=2,1", k,
                   cg_hex(text, line, 16));
    }
    // The same pairs with odd values, where the product is not a whole byte.
    for (int k = 1; k <= 255; k += 18) {
        for (int j = 0; j < 16; j++) {
            cg_canvas_clear(&c);
            CGContextSetAlpha(c.context, k / 255.0);
            CGContextSetGrayFillColor(c.context, 0, (3 + 16 * j) / 255.0);
            CGContextFillRect(c.context, CGRectMake(2, 1, 1, 1));
            line[j] = (uint8_t)at(&c, 2, 1);
        }
        probe_note("alpha", "case=full-odd-k%d j=3,19,35,..,243 hex=%s px=2,1", k,
                   cg_hex(text, line, 16));
    }
    cg_canvas_free(&c);
}

// The values k/1020 at which the stored byte changes: a step of a quarter of a byte.
static void quantize(void)
{
    struct cg_canvas c = cg_canvas_rgba(1, 1);
    char text[9];
    uint8_t last[4] = {1, 1, 1, 1};

    for (int k = 0; k <= 1020; k++) {
        double v = k / 1020.0;
        cg_canvas_clear(&c);
        CGContextSetRGBFillColor(c.context, v, v, v, 1);
        CGContextFillRect(c.context, CGRectMake(0, 0, 1, 1));
        if (k != 0 && memcmp(last, c.bytes, 4) == 0)
            continue;
        memcpy(last, c.bytes, 4);
        probe_note("quantize", "case=gray-k%d byte=%u rgba=%s px=0,0", k, (unsigned)c.bytes[0],
                   cg_hex(text, c.bytes, 4));
    }
    for (int k = 0; k <= 1020; k++) {
        cg_canvas_clear(&c);
        CGContextSetRGBFillColor(c.context, 1, 1, 1, k / 1020.0);
        CGContextFillRect(c.context, CGRectMake(0, 0, 1, 1));
        if (k != 0 && memcmp(last, c.bytes, 4) == 0)
            continue;
        memcpy(last, c.bytes, 4);
        probe_note("quantize", "case=alpha-k%d byte=%u rgba=%s px=0,0", k, (unsigned)c.bytes[3],
                   cg_hex(text, c.bytes, 4));
    }
    cg_canvas_free(&c);
}

static void clear(void)
{
    struct cg_canvas c = cg_canvas_rgba(8, 8);
    CGContextSetRGBFillColor(c.context, 1, 0.5, 0.25, 1);
    CGContextFillRect(c.context, CGRectMake(0, 0, 8, 8));
    CGContextClearRect(c.context, CGRectMake(2.25, 2.5, 3.5, 3));
    rows("clear", &c, "rgba-fractional-x2.25..5.75-y2.5..5.5");
    cg_canvas_free(&c);

    c = cg_canvas_rgba(8, 8);
    CGContextSetRGBFillColor(c.context, 1, 0.5, 0.25, 0.5);
    CGContextFillRect(c.context, CGRectMake(0, 0, 8, 8));
    CGContextSetShouldAntialias(c.context, false);
    CGContextClearRect(c.context, CGRectMake(2.25, 2.5, 3.5, 3));
    rows("clear", &c, "rgba-half-alpha-fractional-aliased");
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextFillRect(c.context, CGRectMake(0, 0, 8, 8));
    CGContextClearRect(c.context, CGRectMake(2.25, 2.5, 3.5, 3));
    rows("clear", &c, "alpha-fractional-x2.25..5.75-y2.5..5.5");
    cg_canvas_free(&c);

    c = cg_canvas_rgba(12, 12);
    CGContextSetRGBFillColor(c.context, 1, 0.5, 0.25, 1);
    CGContextFillRect(c.context, CGRectMake(0, 0, 12, 12));
    CGContextTranslateCTM(c.context, 6, 6);
    CGContextRotateCTM(c.context, M_PI / 6);
    CGContextTranslateCTM(c.context, -6, -6);
    CGContextClearRect(c.context, CGRectMake(3, 3, 6, 6));
    rows("clear", &c, "rgba-rotated-pi/6-rect-3..9");
    cg_canvas_free(&c);
}

static void ctm(void)
{
    struct cg_canvas c = canvas(12, 12);

    CGContextSaveGState(c.context);
    CGContextScaleCTM(c.context, 2.5, 2.5);
    CGContextFillRect(c.context, CGRectMake(1, 1, 1, 1));
    CGContextRestoreGState(c.context);
    rows("ctm", &c, "unit-rect-at-1,1-scale-2.5");

    cg_canvas_clear(&c);
    CGContextSaveGState(c.context);
    CGContextTranslateCTM(c.context, 0.5, 0.5);
    CGContextFillRect(c.context, CGRectMake(1, 1, 1, 1));
    CGContextRestoreGState(c.context);
    rows("ctm", &c, "unit-rect-at-1,1-translate-0.5");

    cg_canvas_clear(&c);
    CGContextSaveGState(c.context);
    CGContextTranslateCTM(c.context, 6, 6);
    CGContextRotateCTM(c.context, M_PI / 4);
    CGContextFillRect(c.context, CGRectMake(-0.5, -0.5, 1, 1));
    CGContextRestoreGState(c.context);
    rows("ctm", &c, "unit-rect-centre-6,6-rotate-pi/4");

    cg_canvas_clear(&c);
    CGContextSaveGState(c.context);
    CGContextTranslateCTM(c.context, 6, 6);
    CGContextRotateCTM(c.context, M_PI / 4);
    CGContextFillRect(c.context, CGRectMake(-2, -2, 4, 4));
    CGContextRestoreGState(c.context);
    rows("ctm", &c, "rect-4x4-centre-6,6-rotate-pi/4");

    cg_canvas_clear(&c);
    CGContextSaveGState(c.context);
    CGContextTranslateCTM(c.context, 0, 12);
    CGContextScaleCTM(c.context, 1, -1);
    CGContextFillRect(c.context, CGRectMake(1, 1, 3, 2));
    CGContextFillRect(c.context, CGRectMake(6.25, 4.25, 1, 1));
    CGContextRestoreGState(c.context);
    rows("ctm", &c, "flip-rect-1,1,3,2-and-6.25,4.25,1,1");

    cg_canvas_free(&c);
}

static void mode(void)
{
    static const struct {
        const char *name;
        CGPathDrawingMode mode;
    } modes[] = {{"fill", kCGPathFill},
                 {"eo-fill", kCGPathEOFill},
                 {"stroke", kCGPathStroke},
                 {"fill-stroke", kCGPathFillStroke},
                 {"eo-fill-stroke", kCGPathEOFillStroke}};
    struct cg_canvas c = canvas(12, 12);

    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        cg_canvas_clear(&c);
        CGContextSetLineWidth(c.context, 2);
        triangle(c.context, 3, 3, 9, 3, 6, 9);
        CGContextDrawPath(c.context, modes[i].mode);
        rows("mode", &c, "%s", modes[i].name);
    }
    // Fill and stroke at alpha one half: is the fill under the stroke seen twice?
    cg_canvas_clear(&c);
    CGContextSetAlpha(c.context, 0.5);
    CGContextSetLineWidth(c.context, 2);
    triangle(c.context, 3, 3, 9, 3, 6, 9);
    CGContextDrawPath(c.context, kCGPathFillStroke);
    rows("mode", &c, "fill-stroke-alpha-half");
    cg_canvas_free(&c);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    sweep("sweep-x", "", false, true, false);
    sweep("sweep-y", "", true, true, false);
    sweep_fine();
    sweep_width();
    diagonal();
    overlap();
    rule();
    aliased();
    circle();
    tiny();
    alpha();
    quantize();
    clear();
    ctm();
    mode();
    return 0;
}
