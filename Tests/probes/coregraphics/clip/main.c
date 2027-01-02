// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What does a clip do to the bytes a fill stores? Whether clip edges are anti-aliased
// and when that is decided, how two clips combine inside one pixel, clipping to a path,
// to several rects and to an image used as a mask, what a save and restore bring back,
// what CGContextGetClipBoundingBox answers, and an empty clip.
//
// Canvases are alpha-only and the fill is opaque unless the case says otherwise. The y
// axis points up: on a canvas H rows high the pixel that covers y = n .. n+1 is memory
// row H-1-n. Rows are printed top row first; single bytes are decimal and name the
// memory pixel as px=<column>,<row-from-top>.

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

static bool same(const struct cg_canvas *a, const struct cg_canvas *b)
{
    return memcmp(a->bytes, b->bytes, a->height * a->row) == 0;
}

static void fill_all(const struct cg_canvas *c)
{
    CGContextFillRect(c->context, CGRectMake(0, 0, (double)c->width, (double)c->height));
}

static void rect(void)
{
    CGRect r = CGRectMake(2.25, 2.5, 3.5, 3);
    struct cg_canvas c = canvas(8, 8);

    CGContextClipToRect(c.context, r);
    fill_all(&c);
    cg_canvas_rows("rect", "x2.25..5.75-y2.5..5.5", &c);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextSetShouldAntialias(c.context, false);
    CGContextClipToRect(c.context, r);
    CGContextSetShouldAntialias(c.context, true);
    fill_all(&c);
    cg_canvas_rows("rect", "aliased-when-clipping", &c);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextClipToRect(c.context, r);
    CGContextSetShouldAntialias(c.context, false);
    fill_all(&c);
    cg_canvas_rows("rect", "aliased-when-filling", &c);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextSetShouldAntialias(c.context, false);
    CGContextClipToRect(c.context, r);
    fill_all(&c);
    cg_canvas_rows("rect", "aliased-both", &c);
    cg_canvas_free(&c);

    // The same rect as a path and CGContextClip.
    c = canvas(8, 8);
    CGContextAddRect(c.context, r);
    CGContextClip(c.context);
    fill_all(&c);
    cg_canvas_rows("rect", "as-path", &c);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextSetShouldAntialias(c.context, false);
    CGContextAddRect(c.context, r);
    CGContextClip(c.context);
    CGContextSetShouldAntialias(c.context, true);
    fill_all(&c);
    cg_canvas_rows("rect", "as-path-aliased-when-clipping", &c);
    cg_canvas_free(&c);

    // An integral clip rect and a fractional fill inside it.
    c = canvas(8, 8);
    CGContextClipToRect(c.context, CGRectMake(2, 2, 4, 4));
    CGContextFillRect(c.context, CGRectMake(1.5, 1.5, 3, 3));
    cg_canvas_rows("rect", "integral-clip-2..6-fill-1.5..4.5", &c);
    cg_canvas_free(&c);
}

// Everything happens in pixel column 2 of the middle row of an 8x3 canvas.
static void product(void)
{
    CGRect half = CGRectMake(0, 0, 2.5, 3);
    struct cg_canvas c = canvas(8, 3);

    CGContextClipToRect(c.context, half);
    CGContextFillRect(c.context, CGRectMake(2, 1, 0.5, 1));
    probe_note("product", "case=clip-left-half-fill-left-half byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_clear(&c);
    CGContextFillRect(c.context, CGRectMake(2.5, 1, 0.5, 1));
    probe_note("product", "case=clip-left-half-fill-right-half byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_clear(&c);
    fill_all(&c);
    probe_note("product", "case=clip-left-half-fill-all byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_clear(&c);
    CGContextFillRect(c.context, CGRectMake(2.25, 1, 0.5, 1));
    probe_note("product", "case=clip-left-half-fill-middle-half byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_free(&c);

    c = canvas(8, 3);
    CGContextClipToRect(c.context, half);
    CGContextClipToRect(c.context, half);
    fill_all(&c);
    probe_note("product", "case=clip-left-half-twice-fill-all byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_free(&c);

    c = canvas(8, 3);
    CGContextClipToRect(c.context, half);
    CGContextClipToRect(c.context, CGRectMake(2.5, 0, 6, 3));
    fill_all(&c);
    probe_note("product", "case=clip-left-half-then-right-half-fill-all byte=%u px=2,1",
               at(&c, 2, 1));
    cg_canvas_free(&c);

    c = canvas(8, 3);
    CGContextClipToRect(c.context, half);
    CGContextClipToRect(c.context, CGRectMake(0, 0, 8, 1.5));
    fill_all(&c);
    probe_note("product", "case=clip-left-half-then-lower-half-fill-all byte=%u px=2,1",
               at(&c, 2, 1));
    cg_canvas_free(&c);

    // The same pairs as paths through CGContextClip.
    c = canvas(8, 3);
    CGContextAddRect(c.context, half);
    CGContextClip(c.context);
    CGContextAddRect(c.context, half);
    CGContextClip(c.context);
    fill_all(&c);
    probe_note("product", "case=path-clip-left-half-twice-fill-all byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_free(&c);

    c = canvas(8, 3);
    CGContextAddRect(c.context, half);
    CGContextClip(c.context);
    CGContextAddRect(c.context, CGRectMake(2.5, 0, 6, 3));
    CGContextClip(c.context);
    fill_all(&c);
    probe_note("product", "case=path-clip-left-half-then-right-half-fill-all byte=%u px=2,1",
               at(&c, 2, 1));
    cg_canvas_free(&c);

    // A slanted clip edge through the pixel, twice.
    for (int times = 1; times <= 2; times++) {
        c = canvas(8, 3);
        for (int i = 0; i < times; i++) {
            CGContextMoveToPoint(c.context, 0, 0);
            CGContextAddLineToPoint(c.context, 2, 0);
            CGContextAddLineToPoint(c.context, 3, 3);
            CGContextAddLineToPoint(c.context, 0, 3);
            CGContextClosePath(c.context);
            CGContextClip(c.context);
        }
        fill_all(&c);
        probe_note("product", "case=slanted-clip-%d-times-fill-all byte=%u px=2,1", times,
                   at(&c, 2, 1));
        cg_canvas_free(&c);
    }

    // A clip at one half and a fill at alpha one half.
    c = canvas(8, 3);
    CGContextClipToRect(c.context, half);
    CGContextSetAlpha(c.context, 0.5);
    fill_all(&c);
    probe_note("product", "case=clip-left-half-fill-all-alpha-half byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_free(&c);
}

static void path(void)
{
    struct cg_canvas c = canvas(16, 16);
    struct cg_canvas d = canvas(16, 16);

    CGContextAddEllipseInRect(c.context, CGRectMake(3, 3, 10, 10));
    probe_note("path", "case=circle-r5 path-empty-before-clip=%d", CGContextIsPathEmpty(c.context));
    CGContextClip(c.context);
    probe_note("path", "case=circle-r5 path-empty-after-clip=%d", CGContextIsPathEmpty(c.context));
    fill_all(&c);
    cg_canvas_rows("path", "circle-r5-clip-fill-all", &c);
    CGContextFillEllipseInRect(d.context, CGRectMake(3, 3, 10, 10));
    probe_note("path", "case=circle-r5-clip-against-direct-fill equal=%d", same(&c, &d));
    cg_canvas_free(&c);
    cg_canvas_free(&d);

    c = canvas(16, 16);
    d = canvas(16, 16);
    CGContextAddEllipseInRect(c.context, CGRectMake(2, 2, 12, 12));
    CGContextAddEllipseInRect(c.context, CGRectMake(5, 5, 6, 6));
    CGContextEOClip(c.context);
    probe_note("path", "case=nested-circles path-empty-after-eo-clip=%d",
               CGContextIsPathEmpty(c.context));
    fill_all(&c);
    cg_canvas_rows("path", "nested-circles-r6-r3-eo-clip-fill-all", &c);
    CGContextAddEllipseInRect(d.context, CGRectMake(2, 2, 12, 12));
    CGContextAddEllipseInRect(d.context, CGRectMake(5, 5, 6, 6));
    CGContextEOFillPath(d.context);
    probe_note("path", "case=nested-circles-eo-clip-against-eo-fill equal=%d", same(&c, &d));
    cg_canvas_free(&c);

    // The same two circles with the winding rule.
    c = canvas(16, 16);
    cg_canvas_clear(&d);
    CGContextAddEllipseInRect(c.context, CGRectMake(2, 2, 12, 12));
    CGContextAddEllipseInRect(c.context, CGRectMake(5, 5, 6, 6));
    CGContextClip(c.context);
    fill_all(&c);
    CGContextFillEllipseInRect(d.context, CGRectMake(2, 2, 12, 12));
    probe_note("path", "case=nested-circles-winding-clip-against-outer-fill equal=%d",
               same(&c, &d));
    cg_canvas_free(&c);

    // A circle clip and a circle fill of the same circle: coverage once or twice?
    c = canvas(16, 16);
    CGContextAddEllipseInRect(c.context, CGRectMake(3, 3, 10, 10));
    CGContextClip(c.context);
    CGContextFillEllipseInRect(c.context, CGRectMake(3, 3, 10, 10));
    cg_canvas_rows("path", "circle-r5-clip-then-fill-same-circle", &c);
    cg_canvas_free(&c);
    cg_canvas_free(&d);
}

static void rects(void)
{
    static const CGRect disjoint[] = {{{0.5, 0.5}, {2, 2}}, {{4.25, 4.25}, {3, 3}}};
    static const CGRect overlapping[] = {{{1.5, 1.5}, {3, 3}}, {{3, 3}, {3.5, 3.5}}};
    static const CGRect same_half[] = {{{0, 0}, {2.5, 3}}, {{0, 0}, {2.5, 3}}};
    static const CGRect two_halves[] = {{{0, 0}, {2.5, 3}}, {{2.5, 0}, {5.5, 3}}};
    struct cg_canvas c = canvas(8, 8);

    CGContextClipToRects(c.context, disjoint, 2);
    fill_all(&c);
    cg_canvas_rows("rects", "disjoint-0.5,0.5,2,2-and-4.25,4.25,3,3", &c);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextClipToRects(c.context, overlapping, 2);
    fill_all(&c);
    cg_canvas_rows("rects", "overlapping-1.5,1.5,3,3-and-3,3,3.5,3.5", &c);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextClipToRects(c.context, disjoint, 1);
    fill_all(&c);
    cg_canvas_rows("rects", "one-rect-0.5,0.5,2,2", &c);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextClipToRects(c.context, disjoint, 0);
    fill_all(&c);
    cg_canvas_rows("rects", "count-0", &c);
    cg_canvas_free(&c);

    c = canvas(8, 3);
    CGContextClipToRects(c.context, same_half, 2);
    fill_all(&c);
    probe_note("rects", "case=same-half-pixel-rect-twice byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_free(&c);

    c = canvas(8, 3);
    CGContextClipToRects(c.context, two_halves, 2);
    fill_all(&c);
    probe_note("rects", "case=abutting-at-2.5 byte=%u px=2,1", at(&c, 2, 1));
    cg_canvas_free(&c);
}

static void nest(void)
{
    struct cg_canvas c = canvas(16, 16);

    CGContextClipToRect(c.context, CGRectMake(2, 2, 12, 9));
    CGContextSaveGState(c.context);
    CGContextAddEllipseInRect(c.context, CGRectMake(3, 3, 10, 10));
    CGContextClip(c.context);
    fill_all(&c);
    cg_canvas_rows("nest", "rect-2,2,12,9-then-circle-r5-inside-save", &c);
    CGContextRestoreGState(c.context);
    CGContextSetAlpha(c.context, 0.25);
    fill_all(&c);
    cg_canvas_rows("nest", "after-restore-fill-all-alpha-quarter-over-it", &c);
    cg_canvas_free(&c);
}

static void box_line(const char *name, CGContextRef context)
{
    char text[256];
    probe_note("box", "case=%s box=%s", name, cg_rect(text, CGContextGetClipBoundingBox(context)));
}

static void box(void)
{
    struct cg_canvas c = canvas(8, 8);
    box_line("initial-8x8", c.context);
    CGContextClipToRect(c.context, CGRectMake(2.25, 2.5, 3.5, 3));
    box_line("rect-2.25,2.5,3.5,3", c.context);
    CGContextResetClip(c.context);
    box_line("after-reset-clip", c.context);
    fill_all(&c);
    cg_canvas_rows("box", "fill-all-after-reset-clip", &c);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextSetShouldAntialias(c.context, false);
    CGContextClipToRect(c.context, CGRectMake(2.25, 2.5, 3.5, 3));
    box_line("rect-2.25,2.5,3.5,3-aliased", c.context);
    cg_canvas_free(&c);

    c = canvas(16, 16);
    CGContextAddEllipseInRect(c.context, CGRectMake(3.25, 3.25, 10, 10));
    CGContextClip(c.context);
    box_line("circle-r5-centre-8.25", c.context);
    cg_canvas_free(&c);

    c = canvas(16, 16);
    CGContextScaleCTM(c.context, 2, 4);
    box_line("16x16-scale-2,4-no-clip", c.context);
    CGContextClipToRect(c.context, CGRectMake(1.1, 1.1, 2.3, 1.3));
    box_line("16x16-scale-2,4-rect-1.1,1.1,2.3,1.3", c.context);
    CGContextScaleCTM(c.context, 0.5, 0.25);
    box_line("16x16-same-clip-ctm-back-to-identity", c.context);
    cg_canvas_free(&c);

    c = canvas(16, 16);
    CGContextTranslateCTM(c.context, 3, 5);
    box_line("16x16-translate-3,5-no-clip", c.context);
    CGContextTranslateCTM(c.context, 0.5, 0.25);
    box_line("16x16-translate-3.5,5.25-no-clip", c.context);
    cg_canvas_free(&c);

    c = canvas(16, 16);
    CGContextRotateCTM(c.context, M_PI / 6);
    box_line("16x16-rotate-pi/6-no-clip", c.context);
    CGContextClipToRect(c.context, CGRectMake(6, 0, 4, 4));
    box_line("16x16-rotate-pi/6-rect-6,0,4,4", c.context);
    cg_canvas_free(&c);

    c = canvas(16, 16);
    CGContextRotateCTM(c.context, M_PI / 2);
    box_line("16x16-rotate-pi/2-no-clip", c.context);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextClipToRect(c.context, CGRectMake(3, 3, 0, 0));
    box_line("empty-rect-3,3,0,0", c.context);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextClipToRect(c.context, CGRectMake(1, 1, 2, 2));
    CGContextClipToRect(c.context, CGRectMake(5, 5, 2, 2));
    box_line("two-disjoint-rects-in-turn", c.context);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextClipToRect(c.context, CGRectMake(-5, -5, 100, 100));
    box_line("rect-larger-than-canvas", c.context);
    cg_canvas_free(&c);

    c = canvas(8, 8);
    CGContextSaveGState(c.context);
    CGContextClipToRect(c.context, CGRectMake(1, 1, 2, 2));
    CGContextSaveGState(c.context);
    CGContextResetClip(c.context);
    box_line("reset-clip-inside-second-save", c.context);
    CGContextRestoreGState(c.context);
    box_line("reset-clip-after-one-restore", c.context);
    CGContextRestoreGState(c.context);
    box_line("reset-clip-after-two-restores", c.context);
    cg_canvas_free(&c);
}

static int which;
static const char *const empty_names[] = {"clip-no-path",
                                          "eo-clip-no-path",
                                          "clip-to-null-rect",
                                          "clip-to-zero-rect",
                                          "clip-to-rects-null-count-0",
                                          "clip-zero-area-path",
                                          "clip-to-infinite-rect",
                                          "clip-to-nan-rect",
                                          "clip-to-negative-rect"};

static void empty_case(void)
{
    const CGRect unused = {{0, 0}, {0, 0}};
    char text[256];
    struct cg_canvas c = canvas(4, 4);

    switch (which) {
    case 0:
        CGContextClip(c.context);
        break;
    case 1:
        CGContextEOClip(c.context);
        break;
    case 2:
        CGContextClipToRect(c.context, CGRectNull);
        break;
    case 3:
        CGContextClipToRect(c.context, CGRectMake(1, 1, 0, 0));
        break;
    case 4:
        /* The header asks for an array, so one of which no rectangle is used. */
        CGContextClipToRects(c.context, &unused, 0);
        break;
    case 5:
        CGContextMoveToPoint(c.context, 1, 1);
        CGContextAddLineToPoint(c.context, 3, 3);
        CGContextClip(c.context);
        break;
    case 6:
        CGContextClipToRect(c.context, CGRectInfinite);
        break;
    case 7:
        CGContextClipToRect(c.context, CGRectMake((double)NAN, 1, 2, 2));
        break;
    default:
        CGContextClipToRect(c.context, CGRectMake(3, 3, -2, -2));
        break;
    }
    fill_all(&c);
    cg_canvas_rows("empty", empty_names[which], &c);
    probe_note("empty", "case=%s box=%s", empty_names[which],
               cg_rect(text, CGContextGetClipBoundingBox(c.context)));
    cg_canvas_free(&c);
}

static void empty(void)
{
    for (which = 0; which < (int)(sizeof(empty_names) / sizeof(empty_names[0])); which++)
        cg_child("empty", empty_names[which], empty_case);
}

static const uint8_t gray_row[4] = {0, 64, 128, 255};
// Premultiplied R, G, B, A: opaque white, opaque black, white at alpha 128, clear.
static const uint8_t rgba_row[16] = {255, 255, 255, 255, 0, 0, 0, 255,
                                     128, 128, 128, 128, 0, 0, 0, 0};
// Gray and alpha, not premultiplied: white at 128, black at 128, white at 255, gray 128 at 255.
static const uint8_t gray_alpha_row[8] = {255, 128, 0, 128, 255, 255, 128, 255};

static CGImageRef make_image(int kind)
{
    CGDataProviderRef provider;
    CGColorSpaceRef space = NULL;
    CGImageRef image = NULL;

    switch (kind) {
    case 0:
        provider = CGDataProviderCreateWithData(NULL, gray_row, sizeof(gray_row), NULL);
        space = CGColorSpaceCreateDeviceGray();
        image = CGImageCreate(4, 1, 8, 8, 4, space, (CGBitmapInfo)kCGImageAlphaNone, provider, NULL,
                              false, kCGRenderingIntentDefault);
        break;
    case 1:
        provider = CGDataProviderCreateWithData(NULL, gray_row, sizeof(gray_row), NULL);
        image = CGImageMaskCreate(4, 1, 8, 8, 4, provider, NULL, false);
        break;
    case 2:
        provider = CGDataProviderCreateWithData(NULL, rgba_row, sizeof(rgba_row), NULL);
        space = CGColorSpaceCreateDeviceRGB();
        image =
            CGImageCreate(4, 1, 8, 32, 16, space,
                          (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big,
                          provider, NULL, false, kCGRenderingIntentDefault);
        break;
    default:
        provider = CGDataProviderCreateWithData(NULL, gray_alpha_row, sizeof(gray_alpha_row), NULL);
        space = CGColorSpaceCreateDeviceGray();
        image = CGImageCreate(4, 1, 8, 16, 8, space, (CGBitmapInfo)kCGImageAlphaLast, provider,
                              NULL, false, kCGRenderingIntentDefault);
        break;
    }
    CGColorSpaceRelease(space);
    CGDataProviderRelease(provider);
    return image;
}

static void mask_case(void)
{
    static const char *const kinds[] = {"gray-image-0-64-128-255", "image-mask-0-64-128-255",
                                        "rgba-image-white-black-halfwhite-clear",
                                        "gray-alpha-image"};
    char name[160];
    CGImageRef image = make_image(which);

    probe_note("mask", "case=%s image-created=%d", kinds[which], image != NULL);
    if (image == NULL)
        return;

    // The mask over the left half of an 8x2 canvas, one image pixel to one canvas pixel.
    struct cg_canvas c = canvas(8, 2);
    CGContextClipToMask(c.context, CGRectMake(0, 0, 4, 2), image);
    fill_all(&c);
    snprintf(name, sizeof(name), "%s-rect-0,0,4,2-of-8x2", kinds[which]);
    cg_canvas_rows("mask", name, &c);
    cg_canvas_free(&c);

    // The mask stretched over the whole canvas, two canvas pixels to one image pixel.
    c = canvas(8, 2);
    CGContextClipToMask(c.context, CGRectMake(0, 0, 8, 2), image);
    fill_all(&c);
    snprintf(name, sizeof(name), "%s-rect-0,0,8,2-of-8x2", kinds[which]);
    cg_canvas_rows("mask", name, &c);
    cg_canvas_free(&c);

    // The mask at a fractional place.
    c = canvas(8, 2);
    CGContextClipToMask(c.context, CGRectMake(2.5, 0, 4, 2), image);
    fill_all(&c);
    snprintf(name, sizeof(name), "%s-rect-2.5,0,4,2-of-8x2", kinds[which]);
    cg_canvas_rows("mask", name, &c);
    cg_canvas_free(&c);

    // A mask and a fill at alpha one half.
    c = canvas(8, 2);
    CGContextClipToMask(c.context, CGRectMake(0, 0, 4, 2), image);
    CGContextSetAlpha(c.context, 0.5);
    fill_all(&c);
    snprintf(name, sizeof(name), "%s-rect-0,0,4,2-of-8x2-alpha-half", kinds[which]);
    cg_canvas_rows("mask", name, &c);
    cg_canvas_free(&c);

    CGImageRelease(image);
}

static void mask_null(void)
{
    struct cg_canvas c = canvas(8, 2);
    CGContextClipToMask(c.context, CGRectMake(0, 0, 4, 2), NULL);
    fill_all(&c);
    cg_canvas_rows("mask", "null-image", &c);
    cg_canvas_free(&c);
}

static void mask(void)
{
    static const char *const kinds[] = {"gray-image", "image-mask", "rgba-image",
                                        "gray-alpha-image"};
    for (which = 0; which < 4; which++)
        cg_child("mask", kinds[which], mask_case);
    cg_child("mask", "null-image", mask_null);
}

// What of a pixel becomes the coverage of a mask that has alpha: four pixels of one row with the
// alphas 255, 128, 1 and 0, in this order and backwards, with a colour of 0 or as large as its
// alpha allows, premultiplied or not.
static void mask_alpha(void)
{
    static const uint8_t alphas[4] = {255, 128, 1, 0};

    for (int kind = 0; kind < 16; kind++) {
        const bool gray = kind & 1, straight = kind & 2, light = kind & 4, backwards = kind & 8;
        const size_t pixel = gray ? 2 : 4;
        uint8_t bytes[16];
        char name[160];

        for (size_t i = 0; i < 4; i++) {
            const uint8_t alpha = alphas[backwards ? 3 - i : i];

            memset(bytes + i * pixel, !light ? 0 : straight ? 255 : alpha, pixel - 1);
            bytes[i * pixel + pixel - 1] = alpha;
        }
        CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, bytes, 4 * pixel, NULL);
        CGColorSpaceRef space =
            gray ? CGColorSpaceCreateDeviceGray() : CGColorSpaceCreateDeviceRGB();
        CGImageRef image = CGImageCreate(
            4, 1, 8, 8 * pixel, 4 * pixel, space,
            (CGBitmapInfo)(straight ? kCGImageAlphaLast : kCGImageAlphaPremultipliedLast), provider,
            NULL, false, kCGRenderingIntentDefault);

        snprintf(name, sizeof(name), "%s-%s-%s-alpha-%s", gray ? "gray-alpha" : "rgba",
                 straight ? "straight" : "premultiplied", light ? "light" : "black",
                 backwards ? "0-1-128-255" : "255-128-1-0");
        if (image == NULL) {
            probe_note("mask-alpha", "case=%s image-created=0", name);
        }
        else {
            struct cg_canvas c = canvas(8, 1);

            CGContextClipToMask(c.context, CGRectMake(0, 0, 4, 1), image);
            fill_all(&c);
            cg_canvas_rows("mask-alpha", name, &c);
            cg_canvas_free(&c);
        }
        CGImageRelease(image);
        CGColorSpaceRelease(space);
        CGDataProviderRelease(provider);
    }
}

static void ctm(void)
{
    struct cg_canvas c = canvas(12, 12);

    CGContextSaveGState(c.context);
    CGContextTranslateCTM(c.context, 6, 6);
    CGContextRotateCTM(c.context, M_PI / 6);
    CGContextTranslateCTM(c.context, -6, -6);
    CGContextClipToRect(c.context, CGRectMake(3, 3, 6, 6));
    CGContextTranslateCTM(c.context, 6, 6);
    CGContextRotateCTM(c.context, -M_PI / 6);
    CGContextTranslateCTM(c.context, -6, -6);
    fill_all(&c);
    cg_canvas_rows("ctm", "clip-rect-3..9-rotated-pi/6-fill-all-unrotated", &c);
    CGContextRestoreGState(c.context);

    // The same rect filled under the same rotation, for comparison.
    struct cg_canvas d = canvas(12, 12);
    CGContextTranslateCTM(d.context, 6, 6);
    CGContextRotateCTM(d.context, M_PI / 6);
    CGContextTranslateCTM(d.context, -6, -6);
    CGContextFillRect(d.context, CGRectMake(3, 3, 6, 6));
    probe_note("ctm", "case=rotated-clip-against-rotated-fill equal=%d", same(&c, &d));
    cg_canvas_free(&c);
    cg_canvas_free(&d);

    // A clip set under scale 2 and a fill after the scale is undone.
    c = canvas(12, 12);
    CGContextScaleCTM(c.context, 2, 2);
    CGContextClipToRect(c.context, CGRectMake(1.25, 1.25, 3, 3));
    CGContextScaleCTM(c.context, 0.5, 0.5);
    fill_all(&c);
    cg_canvas_rows("ctm", "clip-rect-1.25,1.25,3,3-under-scale-2-fill-all-unscaled", &c);
    cg_canvas_free(&c);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    rect();
    product();
    path();
    rects();
    nest();
    box();
    empty();
    mask();
    mask_alpha();
    ctm();
    return 0;
}
