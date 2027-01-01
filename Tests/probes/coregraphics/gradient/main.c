// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How do CGGradient and CGShading become bytes?
//
// Two sums of coregraphics/speed say that a pixel has the colour of its middle, that the edge of a
// circle is not smoothed, and that bytes are rounded to the nearest. Asked here: how finely the
// place along a gradient is divided, in which space and with which alpha colours are mixed, what
// stops in an odd order do, what is painted outside the ends, two circles in every position,
// where a conic gradient begins and which way it runs, when a function is called and with what,
// and how the context's matrix, clip, alpha and blend mode take part. Contexts are sRGB with R, G,
// B, A in memory unless the case says otherwise. Every case ends with the number of pixels that
// are not zero and the sum of all bytes; rows that are all zero, or the same as the row above, are
// not printed.

#include "../cg.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define BOTH_ENDS (kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation)

static const CGFloat black_white[8] = {0, 0, 0, 1, 1, 1, 1, 1};
static const CGFloat red_blue[8] = {1, 0, 0, 1, 0, 0, 1, 1};
static const CGFloat red_green_blue[12] = {1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1};

// Left out arguments. Variables, so that the compiler takes them for any header's nullability.
static const CGFloat *no_numbers;
static CGColorSpaceRef no_space;

static CGColorSpaceRef named(CFStringRef name)
{
    CGColorSpaceRef space = CGColorSpaceCreateWithName(name);
    must(space != NULL, "colour space");
    return space;
}

static CGGradientRef srgb_gradient(const CGFloat *parts, const CGFloat *places, size_t count)
{
    CGColorSpaceRef space = named(kCGColorSpaceSRGB);
    CGGradientRef gradient = CGGradientCreateWithColorComponents(space, parts, places, count);
    CGColorSpaceRelease(space);
    return gradient;
}

__attribute__((format(printf, 3, 4))) static void
print(const char *check, const struct cg_canvas *c, const char *fmt, ...)
{
    char name[160], text[2 * 4 * 64 + 1];
    unsigned pixels = 0;
    unsigned long sum = 0;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(name, sizeof(name), fmt, ap);
    va_end(ap);
    must(c->row <= 4 * 64, "a canvas of at most 64 pixels");
    for (size_t y = 0; y < c->height; y++) {
        const uint8_t *row = c->bytes + y * c->row;
        unsigned long here = 0;
        for (size_t x = 0; x < c->width; x++) {
            unsigned long pixel = 0;
            for (size_t i = 0; i < c->pixel; i++)
                pixel += row[x * c->pixel + i];
            pixels += pixel != 0;
            here += pixel;
        }
        sum += here;
        if (here != 0 && (y == 0 || memcmp(row, row - c->row, c->row) != 0))
            probe_note(check, "case=%s row=%zu hex=%s", name, y, cg_hex(text, row, c->row));
    }
    probe_note(check, "case=%s pixels=%u sum=%lu", name, pixels, sum);
}

static void linear(const struct cg_canvas *c, CGGradientRef gradient, double x0, double y0,
                   double x1, double y1, uint32_t options)
{
    CGContextDrawLinearGradient(c->context, gradient, CGPointMake(x0, y0), CGPointMake(x1, y1),
                                options);
}

static void radial(const struct cg_canvas *c, CGGradientRef gradient, double x0, double y0,
                   double r0, double x1, double y1, double r1, uint32_t options)
{
    CGContextDrawRadialGradient(c->context, gradient, CGPointMake(x0, y0), r0, CGPointMake(x1, y1),
                                r1, options);
}

// ---- along the line ----

// A window of 64 pixels into gradients of many lengths: how finely the place is divided. Eight
// rows, so that noise added against banding would show as rows that differ.
static void steps(void)
{
    static const double lengths[] = {16, 64, 255, 256, 1000, 1024, 4096, 65536};
    static const CGFloat edge[16] = {0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    struct cg_canvas c = cg_canvas_rgba(64, 8);
    CGGradientRef gray = srgb_gradient(black_white, NULL, 2);

    for (size_t i = 0; i < COUNT(lengths); i++)
        for (int part = 0; part < 3; part++) {
            double x = -part * (lengths[i] - 64) / 2;
            if (part > 0 && lengths[i] <= 64)
                continue;
            cg_canvas_clear(&c);
            linear(&c, gray, x, 0, x + lengths[i], 0, 0);
            print("steps", &c, "gray-length%g-from%g", lengths[i], x);
        }
    CGGradientRelease(gray);

    // A rise within 1/256 to 1/65536 of the length, 32 pixels wide on the canvas. A table of
    // colours with fewer entries than that cannot show it.
    for (int bits = 8; bits <= 16; bits += 2) {
        double width = 1.0 / (1 << bits), length = 32 * (double)(1 << bits);
        const CGFloat places[4] = {0, 0.5, 0.5 + width, 1};
        CGGradientRef gradient = srgb_gradient(edge, places, 4);
        cg_canvas_clear(&c);
        linear(&c, gradient, 16 - length / 2, 0, 16 + length / 2, 0, 0);
        print("steps", &c, "rise-in-1/%d", 1 << bits);
        CGGradientRelease(gradient);
    }
    cg_canvas_free(&c);
}

static void stops(void)
{
    static const struct {
        const char *name;
        size_t count;
        CGFloat places[4];
    } cases[] = {
        {"0-0.5-1", 3, {0, 0.5, 1}},           {"0.25-0.5-0.75", 3, {0.25, 0.5, 0.75}},
        {"0-0.5-0.5-1", 4, {0, 0.5, 0.5, 1}},  {"0-0-1-1", 4, {0, 0, 1, 1}},
        {"1-0.5-0", 3, {1, 0.5, 0}},           {"0-0.8-0.3-1", 4, {0, 0.8, 0.3, 1}},
        {"-0.5-0.5-1.5", 3, {-0.5, 0.5, 1.5}}, {"0.5-alone", 1, {0.5}},
    };
    static const CGFloat parts[16] = {1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 1, 1, 1, 1};
    struct cg_canvas c = cg_canvas_rgba(32, 1);

    for (size_t i = 0; i < COUNT(cases); i++)
        for (uint32_t options = 0; options <= BOTH_ENDS; options += BOTH_ENDS) {
            CGGradientRef gradient = srgb_gradient(parts, cases[i].places, cases[i].count);
            probe_note("stops", "case=%s made=%d", cases[i].name, gradient != NULL);
            if (gradient == NULL)
                break;
            cg_canvas_clear(&c);
            linear(&c, gradient, 4, 0, 28, 0, options);
            print("stops", &c, "%s-options%u", cases[i].name, options);
            CGGradientRelease(gradient);
        }
    for (size_t count = 0; count <= 4; count++) {
        CGGradientRef gradient = srgb_gradient(parts, NULL, count);
        probe_note("stops", "case=even-%zu made=%d", count, gradient != NULL);
        if (gradient == NULL)
            continue;
        cg_canvas_clear(&c);
        linear(&c, gradient, 0, 0, 32, 0, 0);
        print("stops", &c, "even-%zu", count);
        CGGradientRelease(gradient);
    }
    cg_canvas_free(&c);
}

// What is painted beyond the ends, and where exactly an end between pixels is.
static void ends(void)
{
    static const double starts[] = {8, 8.25, 8.5, 8.75};
    struct cg_canvas c = cg_canvas_rgba(24, 24);
    CGGradientRef gradient = srgb_gradient(red_blue, NULL, 2);

    for (uint32_t options = 0; options <= BOTH_ENDS; options++) {
        for (size_t i = 0; i < COUNT(starts); i++) {
            cg_canvas_clear(&c);
            linear(&c, gradient, starts[i], 0, starts[i] + 8, 0, options);
            print("ends", &c, "level-from%g-options%u", starts[i], options);
        }
        cg_canvas_clear(&c);
        linear(&c, gradient, 8, 6, 15, 17, options);
        print("ends", &c, "slanted-options%u", options);
        cg_canvas_clear(&c);
        linear(&c, gradient, 12, 12, 12, 12, options);
        print("ends", &c, "one-point-options%u", options);
    }
    CGContextSetShouldAntialias(c.context, false);
    cg_canvas_clear(&c);
    linear(&c, gradient, 8, 6, 15, 17, 0);
    print("ends", &c, "slanted-options0-aliased");
    CGGradientRelease(gradient);
    cg_canvas_free(&c);
}

// ---- colours ----

static void alpha(void)
{
    static const struct {
        const char *name;
        CGFloat parts[8];
    } cases[] = {{"red1-blue0", {1, 0, 0, 1, 0, 0, 1, 0}},
                 {"red0.25-blue0.75", {1, 0, 0, 0.25, 0, 0, 1, 0.75}},
                 {"white1-black0", {1, 1, 1, 1, 0, 0, 0, 0}},
                 {"beyond1", {1.5, -0.5, 0, 1, 0, 2, 0.5, 1.5}}};
    struct cg_canvas c = cg_canvas_rgba(64, 1);

    for (size_t i = 0; i < COUNT(cases); i++)
        for (int over = 0; over < 2; over++) {
            CGGradientRef gradient = srgb_gradient(cases[i].parts, NULL, 2);
            cg_canvas_clear(&c);
            if (over) {
                CGContextSetRGBFillColor(c.context, 1, 1, 1, 1);
                CGContextFillRect(c.context, CGRectMake(0, 0, 64, 1));
            }
            linear(&c, gradient, 0, 0, 64, 0, 0);
            print("alpha", &c, "%s-%s", cases[i].name, over ? "over-white" : "over-nothing");
            CGGradientRelease(gradient);
        }
    cg_canvas_free(&c);
}

// Colours of one space drawn into another: mixed before the conversion or after it.
static void space(void)
{
    const struct {
        const char *name;
        CFStringRef space;
    } spaces[] = {{"srgb", kCGColorSpaceSRGB},
                  {"linear-srgb", kCGColorSpaceLinearSRGB},
                  {"display-p3", kCGColorSpaceDisplayP3},
                  {"extended-linear-srgb", kCGColorSpaceExtendedLinearSRGB}};
    static const CGFloat gray[4] = {0, 1, 1, 1};

    for (size_t to = 0; to < 3; to++) {
        CGColorSpaceRef target = named(spaces[to].space);
        struct cg_canvas c = cg_canvas_make(
            64, 1, 4, target, (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(target);
        must(c.context != NULL, "context");
        for (size_t from = 0; from < COUNT(spaces); from++) {
            CGColorSpaceRef source = named(spaces[from].space);
            CGGradientRef gradient =
                CGGradientCreateWithColorComponents(source, red_green_blue, no_numbers, 3);
            CGColorSpaceRelease(source);
            cg_canvas_clear(&c);
            linear(&c, gradient, 0, 0, 64, 0, 0);
            print("space", &c, "%s-in-%s", spaces[from].name, spaces[to].name);
            CGGradientRelease(gradient);
        }
        CGColorSpaceRef source = named(kCGColorSpaceLinearGray);
        CGGradientRef gradient = CGGradientCreateWithColorComponents(source, gray, no_numbers, 2);
        CGColorSpaceRelease(source);
        cg_canvas_clear(&c);
        linear(&c, gradient, 0, 0, 64, 0, 0);
        print("space", &c, "linear-gray-in-%s", spaces[to].name);
        CGGradientRelease(gradient);
        cg_canvas_free(&c);
    }

    // Into one byte a pixel: grey, and alpha alone.
    static const CGFloat fading[8] = {1, 0, 0, 1, 0, 0, 1, 0.25};
    CGGradientRef gradient = srgb_gradient(fading, NULL, 2);
    CGColorSpaceRef target = CGColorSpaceCreateDeviceGray();
    struct cg_canvas c = cg_canvas_make(64, 1, 1, target, kCGImageAlphaNone);
    CGColorSpaceRelease(target);
    must(c.context != NULL, "grey context");
    linear(&c, gradient, 0, 0, 64, 0, 0);
    print("space", &c, "srgb-in-device-gray");
    cg_canvas_free(&c);
    c = cg_canvas_alpha(64, 1);
    linear(&c, gradient, 0, 0, 64, 0, 0);
    print("space", &c, "srgb-in-alpha-only");
    cg_canvas_free(&c);
    CGGradientRelease(gradient);
}

// Gradients made of CGColor, with a space, without one, and of colours of several spaces.
static void colors(void)
{
    static const CGFloat parts[4] = {0.9, 0.3, 0.1, 0.8}, gray[2] = {0.4, 1};
    static const CGFloat places[2] = {0, 1};
    CGColorSpaceRef spaces[3] = {named(kCGColorSpaceSRGB), named(kCGColorSpaceDisplayP3),
                                 named(kCGColorSpaceGenericGrayGamma2_2)};
    static const char *const names[3] = {"srgb", "p3", "gray"};
    CGColorRef made[3] = {CGColorCreate(spaces[0], parts), CGColorCreate(spaces[1], parts),
                          CGColorCreate(spaces[2], gray)};
    struct cg_canvas c = cg_canvas_rgba(32, 1);

    for (int a = 0; a < 3; a++)
        for (int b = 0; b < 3; b++)
            for (int given = 0; given < 2; given++) {
                const void *pair[2] = {made[a], made[b]};
                CFArrayRef array =
                    CFArrayCreate(kCFAllocatorDefault, pair, 2, &kCFTypeArrayCallBacks);
                CGGradientRef gradient =
                    CGGradientCreateWithColors(given ? spaces[0] : no_space, array, places);
                CFRelease(array);
                probe_note("colors", "case=%s-%s-%s made=%d", names[a], names[b],
                           given ? "in-srgb" : "no-space", gradient != NULL);
                if (gradient == NULL)
                    continue;
                cg_canvas_clear(&c);
                linear(&c, gradient, 0, 0, 32, 0, 0);
                print("colors", &c, "%s-%s-%s", names[a], names[b], given ? "in-srgb" : "no-space");
                CGGradientRelease(gradient);
            }
    for (int i = 0; i < 3; i++) {
        CGColorRelease(made[i]);
        CGColorSpaceRelease(spaces[i]);
    }
    cg_canvas_free(&c);
}

// ---- circles ----

static void circles(void)
{
    static const struct {
        const char *name;
        double x0, y0, r0, x1, y1, r1;
    } cases[] = {
        {"point-to-circle", 12, 12, 0, 12, 12, 10},
        {"ring", 12, 12, 4, 12, 12, 10},
        {"ring-inwards", 12, 12, 10, 12, 12, 4},
        {"focus-inside", 9, 13, 0, 12, 12, 10},
        {"inside-touching", 6, 12, 4, 12, 12, 10},
        {"focus-on-circle", 2, 12, 0, 12, 12, 10},
        {"cone", 6, 12, 2, 17, 12, 5},
        {"cone-shrinking", 6, 12, 5, 17, 12, 2},
        {"cylinder", 6, 12, 4, 17, 13, 4},
        {"circles-that-cross", 9, 12, 5, 14, 12, 6},
        {"cone-to-point", 6, 12, 5, 17, 12, 0},
        {"same-circle", 12, 12, 6, 12, 12, 6},
        {"two-points", 6, 12, 0, 17, 12, 0},
    };
    struct cg_canvas c = cg_canvas_rgba(24, 24);
    CGGradientRef gradient = srgb_gradient(red_blue, NULL, 2);

    for (size_t i = 0; i < COUNT(cases); i++)
        for (uint32_t options = 0; options <= BOTH_ENDS; options++) {
            // One end alone is asked of a few.
            if (options % 3 != 0 && i != 1 && i != 6 && i != 8)
                continue;
            cg_canvas_clear(&c);
            radial(&c, gradient, cases[i].x0, cases[i].y0, cases[i].r0, cases[i].x1, cases[i].y1,
                   cases[i].r1, options);
            print("circles", &c, "%s-options%u", cases[i].name, options);
        }
    CGGradientRelease(gradient);

    // Which circle is on top where several pass a pixel: each has an alpha of its own.
    static const CGFloat fading[8] = {1, 0, 0, 1, 0, 0, 1, 0.25};
    gradient = srgb_gradient(fading, NULL, 2);
    cg_canvas_clear(&c);
    radial(&c, gradient, 6, 12, 5, 17, 12, 2, BOTH_ENDS);
    print("circles", &c, "cone-shrinking-fading-options3");
    CGGradientRelease(gradient);
    cg_canvas_free(&c);
}

static void conic(void)
{
    static const double angles[] = {0, M_PI / 4, M_PI / 2, -M_PI / 2, 3 * M_PI, 1};
    static const CGFloat inner[2] = {0.25, 0.75};
    struct cg_canvas c = cg_canvas_rgba(16, 16);
    CGGradientRef gradient = srgb_gradient(red_green_blue, NULL, 3);

    for (size_t i = 0; i < COUNT(angles); i++) {
        cg_canvas_clear(&c);
        CGContextDrawConicGradient(c.context, gradient, CGPointMake(8, 8), angles[i]);
        print("conic", &c, "centre8,8-angle%g", angles[i]);
    }
    cg_canvas_clear(&c);
    CGContextDrawConicGradient(c.context, gradient, CGPointMake(7.5, 8.5), 0);
    print("conic", &c, "centre7.5,8.5-angle0");
    cg_canvas_clear(&c);
    CGContextDrawConicGradient(c.context, gradient, CGPointMake(-3, 5), 0);
    print("conic", &c, "centre-3,5-angle0");
    CGGradientRelease(gradient);

    // Places that leave the first and the last quarter open.
    gradient = srgb_gradient(red_blue, inner, 2);
    cg_canvas_clear(&c);
    CGContextDrawConicGradient(c.context, gradient, CGPointMake(8, 8), 0);
    print("conic", &c, "places0.25-0.75");
    CGGradientRelease(gradient);
    cg_canvas_free(&c);
}

// ---- the context's state ----

static void matrix(void)
{
    struct cg_canvas c = cg_canvas_rgba(24, 24);
    CGGradientRef gradient = srgb_gradient(red_blue, NULL, 2);
    static const struct {
        const char *name;
        CGAffineTransform m;
    } matrices[] = {{"scale2,1", {2, 0, 0, 1, 0, 0}},
                    {"skewed", {1, 0.5, 0, 1, 0, -4}},
                    {"rotated", {0.8, 0.6, -0.6, 0.8, 6, -4}},
                    {"flat", {1, 0, 0, 0, 0, 12}}};

    for (size_t i = 0; i < COUNT(matrices); i++)
        for (int round = 0; round < 3; round++) {
            static const char *const kinds[3] = {"linear", "radial", "conic"};
            cg_canvas_clear(&c);
            CGContextSaveGState(c.context);
            CGContextConcatCTM(c.context, matrices[i].m);
            if (round == 0)
                linear(&c, gradient, 2, 4, 9, 11, 0);
            else if (round == 1)
                radial(&c, gradient, 6, 10, 1, 6, 10, 5, 0);
            else
                CGContextDrawConicGradient(c.context, gradient, CGPointMake(6, 10), 0);
            CGContextRestoreGState(c.context);
            print("matrix", &c, "%s-%s", kinds[round], matrices[i].name);
        }
    CGGradientRelease(gradient);
    cg_canvas_free(&c);
}

static void state(void)
{
    struct cg_canvas c = cg_canvas_rgba(24, 24);
    CGGradientRef gradient = srgb_gradient(red_blue, NULL, 2);
    static const struct {
        const char *name;
        double alpha;
        CGBlendMode mode;
        bool clipped;
    } cases[] = {{"alpha0.5", 0.5, kCGBlendModeNormal, false},
                 {"copy", 1, kCGBlendModeCopy, false},
                 {"copy-alpha0.5", 0.5, kCGBlendModeCopy, false},
                 {"clear", 1, kCGBlendModeClear, false},
                 {"clipped", 1, kCGBlendModeNormal, true},
                 {"clipped-copy", 1, kCGBlendModeCopy, true}};
    for (size_t i = 0; i < COUNT(cases); i++) {
        cg_canvas_clear(&c);
        CGContextSaveGState(c.context);
        CGContextSetRGBFillColor(c.context, 0, 1, 0, 1);
        CGContextFillRect(c.context, CGRectMake(0, 0, 24, 24));
        if (cases[i].clipped) {
            CGContextAddEllipseInRect(c.context, CGRectMake(3, 3, 18, 18));
            CGContextClip(c.context);
        }
        CGContextSetAlpha(c.context, cases[i].alpha);
        CGContextSetBlendMode(c.context, cases[i].mode);
        linear(&c, gradient, 6, 0, 18, 0, 0);
        CGContextRestoreGState(c.context);
        print("state", &c, "linear-over-green-%s", cases[i].name);
    }

    // The current path is neither used nor removed.
    cg_canvas_clear(&c);
    CGContextAddRect(c.context, CGRectMake(2, 2, 4, 4));
    linear(&c, gradient, 0, 0, 24, 0, 0);
    probe_note("state", "case=path-after-gradient empty=%d", CGContextIsPathEmpty(c.context));
    CGGradientRelease(gradient);
    cg_canvas_free(&c);
}

// ---- functions and shadings ----

struct record {
    unsigned calls, released;
    double low, high, first[12];
    int shape; // 0: a ramp, 1: a jump at 0.5, 2: beyond 0 to 1, 3: writes nothing
};

static void evaluate(void *info, const CGFloat *in, CGFloat *out)
{
    struct record *r = info;
    if (r->calls < COUNT(r->first))
        r->first[r->calls] = in[0];
    r->low = r->calls == 0 || in[0] < r->low ? in[0] : r->low;
    r->high = r->calls == 0 || in[0] > r->high ? in[0] : r->high;
    r->calls++;
    if (r->shape == 3)
        return;
    double t = r->shape == 1 ? in[0] >= 0.5 : in[0];
    out[0] = r->shape == 2 ? 3 * t - 1 : t;
    out[1] = 0;
    out[2] = 1 - t;
    out[3] = 1;
}

static void forget(void *info)
{
    ((struct record *)info)->released++;
}

static void print_calls(const char *name, const char *when, const struct record *r)
{
    char text[COUNT(r->first) * 32] = "", low[32], high[32], one[32];
    for (size_t i = 0; i < r->calls && i < COUNT(r->first); i++) {
        size_t used = strlen(text);
        snprintf(text + used, sizeof(text) - used, "%s%s", i > 0 ? "," : "",
                 cg_num(one, r->first[i]));
    }
    probe_note("function", "case=%s when=%s calls=%u released=%u low=%s high=%s first=%s", name,
               when, r->calls, r->released, cg_num(low, r->low), cg_num(high, r->high), text);
}

static void function(void)
{
    static const CGFloat unit[2] = {0, 1}, half[2] = {0.25, 0.75}, longer[2] = {-1, 3};
    static const CGFloat range[8] = {0, 1, 0, 1, 0, 1, 0, 1};
    static const CGFloat narrow[8] = {0.25, 0.75, 0, 1, 0, 1, 0, 1};
    static const CGFunctionCallbacks calls = {0, evaluate, forget};
    const struct {
        const char *name;
        const CGFloat *domain, *range;
        int shape;
        double length;
        bool extend;
    } cases[] = {{"ramp", unit, range, 0, 64, false},
                 {"ramp-length8", unit, range, 0, 8, false},
                 {"ramp-length4096", unit, range, 0, 4096, false},
                 {"ramp-extended", unit, range, 0, 32, true},
                 {"domain0.25-0.75", half, range, 0, 64, false},
                 {"domain-1-3", longer, range, 0, 64, false},
                 {"no-domain", NULL, range, 0, 64, false},
                 {"range0.25-0.75", unit, narrow, 0, 64, false},
                 {"no-range", unit, NULL, 2, 64, false},
                 {"jump", unit, range, 1, 64, false},
                 {"writes-nothing", unit, range, 3, 64, false}};
    CGColorSpaceRef srgb = named(kCGColorSpaceSRGB);
    struct cg_canvas c = cg_canvas_rgba(64, 2);

    for (size_t i = 0; i < COUNT(cases); i++) {
        struct record r = {.shape = cases[i].shape};
        CGFunctionRef f = CGFunctionCreate(&r, 1, cases[i].domain, 4, cases[i].range, &calls);
        probe_note("function", "case=%s made=%d", cases[i].name, f != NULL);
        if (f == NULL)
            continue;
        double start = cases[i].extend ? 16 : 0;
        CGShadingRef shading = CGShadingCreateAxial(srgb, CGPointMake(start, 0),
                                                    CGPointMake(start + cases[i].length, 0), f,
                                                    cases[i].extend, cases[i].extend);
        print_calls(cases[i].name, "made", &r);
        probe_note("function", "case=%s shading=%d", cases[i].name, shading != NULL);
        if (shading != NULL) {
            cg_canvas_clear(&c);
            CGContextDrawShading(c.context, shading);
            print_calls(cases[i].name, "drawn", &r);
            print("function", &c, "%s", cases[i].name);
            CGContextDrawShading(c.context, shading);
            print_calls(cases[i].name, "drawn-again", &r);
        }
        CGFunctionRelease(f);
        CGShadingRelease(shading);
        print_calls(cases[i].name, "released", &r);
    }

    // Circles, and a number of outputs that does not fit the space.
    struct record r = {0};
    CGFunctionRef f = CGFunctionCreate(&r, 1, unit, 4, range, &calls);
    struct cg_canvas square = cg_canvas_rgba(24, 24);
    CGShadingRef shading =
        CGShadingCreateRadial(srgb, CGPointMake(6, 12), 2, CGPointMake(17, 12), 5, f, false, true);
    probe_note("function", "case=radial shading=%d", shading != NULL);
    if (shading != NULL) {
        CGContextDrawShading(square.context, shading);
        print_calls("radial", "drawn", &r);
        print("function", &square, "radial");
    }
    CGShadingRelease(shading);
    CGFunctionRelease(f);
    cg_canvas_free(&square);
    for (size_t outputs = 1; outputs <= 5; outputs++) {
        f = CGFunctionCreate(&r, 1, unit, outputs, no_numbers, &calls);
        shading = f == NULL ? NULL
                            : CGShadingCreateAxial(srgb, CGPointMake(0, 0), CGPointMake(64, 0), f,
                                                   false, false);
        probe_note("function", "case=outputs%zu made=%d shading=%d", outputs, f != NULL,
                   shading != NULL);
        CGShadingRelease(shading);
        CGFunctionRelease(f);
    }
    CGColorSpaceRelease(srgb);
    cg_canvas_free(&c);
}

// What can be made of wrong arguments. Each in a process of its own.
static void without_space(void)
{
    probe_note("wrong", "case=components-no-space made=%d",
               CGGradientCreateWithColorComponents(no_space, red_blue, no_numbers, 2) != NULL);
}

static void empty_colors(void)
{
    const void *unused[1] = {kCFBooleanTrue};
    CFArrayRef none = CFArrayCreate(kCFAllocatorDefault, unused, 0, &kCFTypeArrayCallBacks);
    probe_note("wrong", "case=no-colors made=%d",
               CGGradientCreateWithColors(no_space, none, no_numbers) != NULL);
}

static void null_gradient(void)
{
    struct cg_canvas c = cg_canvas_rgba(8, 8);
    linear(&c, NULL, 0, 0, 8, 0, BOTH_ENDS);
    print("wrong", &c, "null-gradient");
}

static void not_finite(void)
{
    struct cg_canvas c = cg_canvas_rgba(8, 8);
    CGGradientRef gradient = srgb_gradient(red_blue, NULL, 2);
    linear(&c, gradient, NAN, 0, 8, 0, BOTH_ENDS);
    print("wrong", &c, "start-nan");
    linear(&c, gradient, 0, 0, INFINITY, 0, BOTH_ENDS);
    print("wrong", &c, "end-infinite");
    radial(&c, gradient, 4, 4, 0, 4, 4, INFINITY, BOTH_ENDS);
    print("wrong", &c, "radius-infinite");
}

static void negative_radius(void)
{
    struct cg_canvas c = cg_canvas_rgba(24, 24);
    CGGradientRef gradient = srgb_gradient(red_blue, NULL, 2);
    radial(&c, gradient, 12, 12, -4, 12, 12, 10, 0);
    print("wrong", &c, "negative-radius");
}

static void nan_place(void)
{
    static const CGFloat places[3] = {0, NAN, 1};
    struct cg_canvas c = cg_canvas_rgba(32, 1);
    CGGradientRef gradient = srgb_gradient(red_green_blue, places, 3);
    probe_note("wrong", "case=place-nan made=%d", gradient != NULL);
    if (gradient != NULL)
        linear(&c, gradient, 0, 0, 32, 0, 0);
    print("wrong", &c, "place-nan");
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    cg_child("steps", "all", steps);
    cg_child("stops", "all", stops);
    cg_child("ends", "all", ends);
    cg_child("alpha", "all", alpha);
    cg_child("space", "all", space);
    cg_child("colors", "all", colors);
    cg_child("circles", "all", circles);
    cg_child("conic", "all", conic);
    cg_child("matrix", "all", matrix);
    cg_child("state", "all", state);
    cg_child("function", "all", function);
    cg_child("wrong", "components-no-space", without_space);
    cg_child("wrong", "no-colors", empty_colors);
    cg_child("wrong", "null-gradient", null_gradient);
    cg_child("wrong", "not-finite", not_finite);
    cg_child("wrong", "negative-radius", negative_radius);
    cg_child("wrong", "place-nan", nan_place);
    return 0;
}
