// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What does a pixel become that a shape covers in part?
//
// coregraphics/blend asked this for one colour in R, G, B and alpha. Open are the formats of one
// and two bytes, the modes copy and clear there, and the pixels of a gradient, which have a colour
// each. The coverage of pixel i is i/16 of a pixel's height, and the sources go over several
// destinations. CGContextClearRect through a clip inside a pixel is asked as well.

#include "../cg.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const struct {
    const char *name;
    CGBlendMode mode;
} modes[] = {
    {"normal", kCGBlendModeNormal}, {"copy", kCGBlendModeCopy}, {"clear", kCGBlendModeClear}};

static const char *const formats[] = {"gray", "gray-alpha", "alpha", "rgba", "rgbx"};

static struct cg_canvas canvas_of(int format)
{
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray(), rgb = CGColorSpaceCreateDeviceRGB();
    struct cg_canvas c = format == 2   ? cg_canvas_alpha(17, 1)
                         : format == 0 ? cg_canvas_make(17, 1, 1, gray, kCGImageAlphaNone)
                         : format == 1
                             ? cg_canvas_make(17, 1, 2, gray, kCGImageAlphaPremultipliedLast)
                             : cg_canvas_make(17, 1, 4, rgb,
                                              format == 3 ? kCGImageAlphaPremultipliedLast
                                                          : kCGImageAlphaNoneSkipLast);
    must(c.context != NULL, "context");
    CGColorSpaceRelease(gray);
    CGColorSpaceRelease(rgb);
    return c;
}

// One path, so that it is no single rectangle: bars of i/16 of a pixel's height.
static void add_bars(CGContextRef c)
{
    for (int i = 1; i <= 16; i++)
        CGContextAddRect(c, CGRectMake(i, 0, 1, i / 16.0));
}

static void print(const char *check, const struct cg_canvas *c, const char *name)
{
    char text[2 * 4 * 17 + 1];
    probe_note(check, "case=%s hex=%s", name, cg_hex(text, c->bytes, c->row));
}

static const double under[][2] = {{0, 0}, {1, 1}, {0.4, 1}, {0.7, 0.5}}; // gray and alpha

static void color(void)
{
    static const double over[][2] = {{0, 1}, {1, 1}, {0.3, 1}, {0.8, 0.6}, {1, 0.25}};
    for (int format = 0; format < (int)COUNT(formats); format++)
        for (size_t m = 0; m < COUNT(modes); m++)
            for (size_t u = 0; u < COUNT(under); u++)
                for (size_t o = 0; o < COUNT(over); o++) {
                    char name[128];
                    struct cg_canvas c = canvas_of(format);
                    CGContextSetGrayFillColor(c.context, under[u][0], under[u][1]);
                    CGContextFillRect(c.context, CGRectMake(0, 0, 17, 1));
                    CGContextSetGrayFillColor(c.context, over[o][0], over[o][1]);
                    CGContextSetBlendMode(c.context, modes[m].mode);
                    add_bars(c.context);
                    CGContextFillPath(c.context);
                    snprintf(name, sizeof(name), "%s-%s-under%g,%g-over%g,%g", formats[format],
                             modes[m].name, under[u][0], under[u][1], over[o][0], over[o][1]);
                    print("color", &c, name);
                    cg_canvas_free(&c);
                }
}

// The same through a clip. Both places have one colour, so that dithering has no part in it.
static void gradient(void)
{
    static const double over[][2] = {{1, 1}, {0.2, 1}, {0.8, 0.6}};
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
    for (int format = 0; format < (int)COUNT(formats); format++)
        for (size_t m = 0; m < COUNT(modes); m++)
            for (size_t u = 0; u < COUNT(under); u++)
                for (size_t o = 0; o < COUNT(over); o++)
                    for (int flat = 0; flat < 2; flat++) {
                        char name[128];
                        const CGFloat parts[4] = {over[o][0], over[o][1], over[o][0], over[o][1]};
                        struct cg_canvas c = canvas_of(format);
                        CGGradientRef made =
                            CGGradientCreateWithColorComponents(gray, parts, NULL, 2);
                        CGContextSetGrayFillColor(c.context, under[u][0], under[u][1]);
                        CGContextFillRect(c.context, CGRectMake(0, 0, 17, 1));
                        add_bars(c.context);
                        CGContextClip(c.context);
                        CGContextSetBlendMode(c.context, modes[m].mode);
                        if (flat) { // the colour itself through the same clip, to compare
                            CGContextSetGrayFillColor(c.context, over[o][0], over[o][1]);
                            CGContextFillRect(c.context, CGRectMake(0, 0, 17, 1));
                        }
                        else {
                            CGContextDrawLinearGradient(c.context, made, CGPointMake(0, 0),
                                                        CGPointMake(17, 0), 0);
                        }
                        snprintf(name, sizeof(name), "%s-%s-%s-under%g,%g-over%g,%g",
                                 flat ? "color" : "gradient", formats[format], modes[m].name,
                                 under[u][0], under[u][1], over[o][0], over[o][1]);
                        print("gradient", &c, name);
                        CGGradientRelease(made);
                        cg_canvas_free(&c);
                    }
    CGColorSpaceRelease(gray);
}

static void clear(void)
{
    static const double clips[][2] = {{0, 1}, {0, 0.5}, {0.5, 1}, {0.25, 0.75}};
    for (size_t i = 0; i < COUNT(clips); i++)
        for (size_t k = 0; k < COUNT(clips); k++)
            for (int aliased = 0; aliased < 2; aliased++) {
                char name[128];
                struct cg_canvas c = canvas_of(3);
                CGContextSetGrayFillColor(c.context, 1, 1);
                CGContextFillRect(c.context, CGRectMake(0, 0, 17, 1));
                CGContextClipToRect(c.context,
                                    CGRectMake(1, clips[i][0], 9.5, clips[i][1] - clips[i][0]));
                CGContextSetShouldAntialias(c.context, !aliased);
                CGContextClearRect(c.context,
                                   CGRectMake(4.5, clips[k][0], 12, clips[k][1] - clips[k][0]));
                snprintf(name, sizeof(name), "%s-clip%g-%g-rect%g-%g",
                         aliased ? "aliased" : "smooth", clips[i][0], clips[i][1], clips[k][0],
                         clips[k][1]);
                print("clear", &c, name);
                cg_canvas_free(&c);
            }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    cg_child("color", "all", color);
    cg_child("gradient", "all", gradient);
    cg_child("clear", "all", clear);
    return 0;
}
