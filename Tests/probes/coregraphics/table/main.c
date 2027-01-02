// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How large is the table of colours of a gradient, when is it made again, and which space is
// "generic"?
//
// coregraphics/gradient showed that a gradient has a table whose size follows its length in pixels.
// A CGShading calls its function once for each colour of the table, so here the calls are counted:
// under each kind of matrix, for lines and for circles, and for one shading that is drawn several
// times. Then gradients without a colour space are printed beside those in named ones.

#include "../cg.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static CGColorSpaceRef no_space; // a variable, for any header's nullability

struct calls {
    unsigned count;
    double least, most;
};

static void evaluate(void *info, const CGFloat *in, CGFloat *out)
{
    struct calls *calls = info;
    if (calls->count == 0 || in[0] < calls->least)
        calls->least = in[0];
    if (calls->count == 0 || in[0] > calls->most)
        calls->most = in[0];
    calls->count++;
    out[0] = in[0];
    out[1] = 0;
    out[2] = 1 - in[0];
    out[3] = 1;
}

static CGShadingRef shading(struct calls *calls, bool circles, double length)
{
    static const CGFloat range[8] = {0, 1, 0, 1, 0, 1, 0, 1}, domain[2] = {0, 1};
    static const CGFunctionCallbacks callbacks = {0, evaluate, NULL};
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGFunctionRef function = CGFunctionCreate(calls, 1, domain, 4, range, &callbacks);
    must(space != NULL && function != NULL, "function");
    CGShadingRef made = circles
                            ? CGShadingCreateRadial(space, CGPointMake(8, 8), 0, CGPointMake(8, 8),
                                                    length, function, false, false)
                            : CGShadingCreateAxial(space, CGPointMake(0, 0), CGPointMake(length, 0),
                                                   function, false, false);
    must(made != NULL, "shading");
    CGFunctionRelease(function);
    CGColorSpaceRelease(space);
    return made;
}

static void draw(struct cg_canvas *c, CGShadingRef what, CGAffineTransform m)
{
    CGContextSaveGState(c->context);
    CGContextConcatCTM(c->context, m);
    CGContextDrawShading(c->context, what);
    CGContextRestoreGState(c->context);
}

static const struct {
    const char *name;
    CGAffineTransform m;
} matrices[] = {
    {"none", {1, 0, 0, 1, 0, 0}},
    {"moved", {1, 0, 0, 1, 3.5, 2}},
    {"flipped", {1, 0, 0, -1, 0, 16}},
    {"scaled-2", {2, 0, 0, 2, 0, 0}},
    {"scaled-3", {3, 0, 0, 3, 0, 0}},
    {"scaled-half", {0.5, 0, 0, 0.5, 0, 0}},
    {"scaled-x-4", {4, 0, 0, 1, 0, 0}},
    {"scaled-y-4", {1, 0, 0, 4, 0, 0}},
    {"quarter", {0, 1, -1, 0, 16, 0}},
    {"turned", {0.8, 0.6, -0.6, 0.8, 0, 0}},
    {"turned-2", {1.6, 1.2, -1.2, 1.6, 0, 0}},
    {"turned-half", {0.4, 0.3, -0.3, 0.4, 0, 0}},
    {"slanted", {1, 0, 0.5, 1, 0, 0}},
    {"slanted-3", {3, 0, 1.5, 3, 0, 0}},
};

static void size(void)
{
    static const double lengths[] = {1,   7,   14,  30,  64,  100,  126,
                                     127, 142, 143, 200, 500, 1000, 5000};
    struct cg_canvas c = cg_canvas_rgba(16, 16);
    for (size_t m = 0; m < COUNT(matrices); m++)
        for (int circles = 0; circles < 2; circles++)
            for (size_t i = 0; i < COUNT(lengths); i++) {
                struct calls calls = {0, 0, 0};
                char least[32], most[32];
                CGShadingRef what = shading(&calls, circles, lengths[i]);
                draw(&c, what, matrices[m].m);
                probe_note("size", "case=%s-%s-%g calls=%u least=%s most=%s",
                           circles ? "circles" : "line", matrices[m].name, lengths[i], calls.count,
                           cg_num(least, calls.least), cg_num(most, calls.most));
                CGShadingRelease(what);
            }
    cg_canvas_free(&c);
}

// One shading of 100 units, drawn four times with one scale and then another.
static void again(void)
{
    static const double scales[][4] = {
        {1, 1, 1, 1}, {4, 1, 4, 1},       {1, 4, 1, 4},
        {2, 3, 4, 5}, {1, 1.2, 1.4, 1.6}, {4, 3.9, 4.1, 4},
    };
    struct cg_canvas c = cg_canvas_rgba(16, 16);
    for (int turned = 0; turned < 2; turned++)
        for (int circles = 0; circles < 2; circles++)
            for (size_t i = 0; i < COUNT(scales); i++) {
                struct calls calls = {0, 0, 0};
                unsigned seen[4], before = 0;
                CGShadingRef what = shading(&calls, circles, 100);
                for (int k = 0; k < 4; k++) {
                    const double s = scales[i][k];
                    draw(&c, what,
                         turned ? CGAffineTransformMake(0.8 * s, 0.6 * s, -0.6 * s, 0.8 * s, 0, 0)
                                : CGAffineTransformMakeScale(s, s));
                    seen[k] = calls.count - before;
                    before = calls.count;
                }
                probe_note("again", "case=%s-%s scales=%g,%g,%g,%g calls=%u,%u,%u,%u",
                           circles ? "circles" : "line", turned ? "turned" : "straight",
                           scales[i][0], scales[i][1], scales[i][2], scales[i][3], seen[0], seen[1],
                           seen[2], seen[3]);
                CGShadingRelease(what);
            }
    cg_canvas_free(&c);
}

// ---- a gradient without a space ----

static void print_gradient(const char *name, const char *colors, CGGradientRef gradient)
{
    struct cg_canvas c = cg_canvas_rgba(64, 1);
    char text[2 * 4 * 64 + 1];
    probe_note("generic", "case=%s-%s made=%d", colors, name, gradient != NULL);
    if (gradient != NULL) {
        CGContextDrawLinearGradient(c.context, gradient, CGPointMake(0, 0), CGPointMake(64, 0), 0);
        probe_note("generic", "case=%s-%s hex=%s", colors, name, cg_hex(text, c.bytes, c.row));
    }
    cg_canvas_free(&c);
}

static void generic(void)
{
    const struct {
        const char *name;
        CFStringRef space;
    } spaces[] = {
        {"srgb", kCGColorSpaceSRGB},
        {"generic-rgb", kCGColorSpaceGenericRGB},
        {"generic-rgb-linear", kCGColorSpaceGenericRGBLinear},
        {"linear-srgb", kCGColorSpaceLinearSRGB},
        {"extended-srgb", kCGColorSpaceExtendedSRGB},
        {"extended-linear-srgb", kCGColorSpaceExtendedLinearSRGB},
        {"display-p3", kCGColorSpaceDisplayP3},
        {"adobe-rgb", kCGColorSpaceAdobeRGB1998},
    };
    static const CGFloat red_cyan[2][4] = {{1, 0, 0, 1}, {0, 1, 1, 1}};
    static const CGFloat some[2][4] = {{0.9, 0.3, 0.1, 1}, {0.1, 0.4, 0.8, 0.5}};
    const struct {
        const char *name, *in;
        const CGFloat (*numbers)[4];
        CFStringRef space;
    } colors[] = {
        {"red-cyan", "srgb", red_cyan, kCGColorSpaceSRGB},
        {"some", "srgb", some, kCGColorSpaceSRGB},
        {"some-p3", "p3", some, kCGColorSpaceDisplayP3},
    };
    for (size_t k = 0; k < COUNT(colors); k++) {
        CGColorSpaceRef from = CGColorSpaceCreateWithName(colors[k].space);
        const void *items[2] = {CGColorCreate(from, colors[k].numbers[0]),
                                CGColorCreate(from, colors[k].numbers[1])};
        CFArrayRef array = CFArrayCreate(NULL, items, 2, &kCFTypeArrayCallBacks);
        print_gradient("no-space", colors[k].name,
                       CGGradientCreateWithColors(no_space, array, NULL));
        for (size_t i = 0; i < COUNT(spaces); i++) {
            CGColorSpaceRef space = CGColorSpaceCreateWithName(spaces[i].space);
            print_gradient(spaces[i].name, colors[k].name,
                           space != NULL ? CGGradientCreateWithColors(space, array, NULL) : NULL);
        }
        CGColorSpaceRef device = CGColorSpaceCreateDeviceRGB();
        print_gradient("device-rgb", colors[k].name,
                       CGGradientCreateWithColors(device, array, NULL));
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    cg_child("size", "all", size);
    cg_child("again", "all", again);
    cg_child("generic", "all", generic);
    return 0;
}
