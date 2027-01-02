// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What is the graphics state of a context, and what is not? The order in which the
// CTM calls multiply, the conversions between user and device space, what a save and
// restore bring back, in which space the current path is kept and which calls clear
// it, path calls without a current point, painting without a path, the ways to set a
// fill colour, the defaults of a new context, and alpha values outside 0 .. 1.
//
// The y axis points up: on a canvas H rows high the pixel that covers y = n .. n+1 is
// memory row H-1-n. Rows are printed top row first; single bytes are decimal.

#include "../cg.h"

static struct cg_canvas canvas(size_t width, size_t height)
{
    struct cg_canvas c = cg_canvas_alpha(width, height);
    CGContextSetGrayFillColor(c.context, 0, 1);
    CGContextSetGrayStrokeColor(c.context, 0, 1);
    return c;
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

static void ctm_line(const char *check, const char *name, CGContextRef context)
{
    char text[256];
    probe_note(check, "case=%s ctm=%s", name, cg_transform(text, CGContextGetCTM(context)));
}

struct dump {
    const char *check, *name;
    int index;
};

static void dump_element(void *info, const CGPathElement *element)
{
    static const char *const types[] = {"move", "line", "quad", "curve", "close"};
    static const int counts[] = {1, 1, 2, 3, 0};
    struct dump *d = info;
    char points[3 * 80] = "";
    size_t used = 0;
    int type = (int)element->type;

    if (type < 0 || type > 4) {
        probe_note(d->check, "case=%s element=%d type=%d", d->name, d->index++, type);
        return;
    }
    for (int i = 0; i < counts[type]; i++) {
        char text[256];
        used += (size_t)snprintf(points + used, sizeof(points) - used, "%s%s", i ? ";" : "",
                                 cg_point(text, element->points[i]));
    }
    probe_note(d->check, "case=%s element=%d type=%s points=%s", d->name, d->index++, types[type],
               points);
}

// Prints whether there is a path, its current point, its bounding box and its elements.
static void path_line(const char *check, const char *name, CGContextRef context)
{
    char point[256], box[256];
    struct dump d = {check, name, 0};
    bool is_empty = CGContextIsPathEmpty(context);
    CGPathRef path = CGContextCopyPath(context);

    probe_note(check, "case=%s empty=%d current-point=%s box=%s copy=%s", name, is_empty,
               cg_point(point, CGContextGetPathCurrentPoint(context)),
               cg_rect(box, CGContextGetPathBoundingBox(context)), path ? "path" : "null");
    if (path != NULL) {
        CGPathApply(path, &d, dump_element);
        probe_note(check, "case=%s elements=%d", name, d.index);
        CGPathRelease(path);
    }
}

static int which;

static void ctm_singular(void)
{
    static const char *const names[] = {"scale-0,0",  "scale-0,1",    "concat-1,2,2,4",
                                        "concat-nan", "scale-1e-200", "scale-inf"};
    char a[256], b[256], c[256], name[64];
    struct cg_canvas v = canvas(8, 8);

    CGContextTranslateCTM(v.context, 1, 2);
    switch (which) {
    case 0:
        CGContextScaleCTM(v.context, 0, 0);
        break;
    case 1:
        CGContextScaleCTM(v.context, 0, 1);
        break;
    case 2:
        CGContextConcatCTM(v.context, CGAffineTransformMake(1, 2, 2, 4, 0, 0));
        break;
    case 3:
        CGContextConcatCTM(v.context, CGAffineTransformMake((double)NAN, 0, 0, 1, 0, 0));
        break;
    case 4:
        CGContextScaleCTM(v.context, 1e-200, 1e-200);
        break;
    default:
        CGContextScaleCTM(v.context, (double)INFINITY, 1);
        break;
    }
    snprintf(name, sizeof(name), "singular-%s", names[which]);
    ctm_line("ctm", name, v.context);
    probe_note("ctm", "case=%s point-3,4-to-device=%s size-3,4-to-device=%s", name,
               cg_point(a, CGContextConvertPointToDeviceSpace(v.context, CGPointMake(3, 4))),
               cg_size(b, CGContextConvertSizeToDeviceSpace(v.context, CGSizeMake(3, 4))));
    probe_note("ctm", "case=%s point-3,4-to-user=%s size-3,4-to-user=%s rect-1,2,3,4-to-user=%s",
               name, cg_point(a, CGContextConvertPointToUserSpace(v.context, CGPointMake(3, 4))),
               cg_size(b, CGContextConvertSizeToUserSpace(v.context, CGSizeMake(3, 4))),
               cg_rect(c, CGContextConvertRectToUserSpace(v.context, CGRectMake(1, 2, 3, 4))));
    CGContextFillRect(v.context, CGRectMake(0, 0, 4, 4));
    cg_canvas_rows("ctm", name, &v);
    cg_canvas_free(&v);
}

static void ctm(void)
{
    static const char *const ops[] = {"translate-5,7", "scale-4,5",          "rotate-pi/2",
                                      "rotate-pi/6",   "concat-1,2,3,4,5,6", "rotate-pi",
                                      "scale--1,1"};
    char a[256], b[256], c[256];
    struct cg_canvas v = canvas(8, 8);

    ctm_line("ctm", "new-8x8", v.context);
    probe_note("ctm", "case=new-8x8 user-to-device=%s",
               cg_transform(a, CGContextGetUserSpaceToDeviceSpaceTransform(v.context)));
    cg_canvas_free(&v);

    // Each call on the CTM that translate(10,20) then scale(2,3) leave.
    for (int op = 0; op < 7; op++) {
        v = canvas(8, 8);
        CGContextTranslateCTM(v.context, 10, 20);
        CGContextScaleCTM(v.context, 2, 3);
        if (op == 0)
            ctm_line("ctm", "base-translate-10,20-scale-2,3", v.context);
        switch (op) {
        case 0:
            CGContextTranslateCTM(v.context, 5, 7);
            break;
        case 1:
            CGContextScaleCTM(v.context, 4, 5);
            break;
        case 2:
            CGContextRotateCTM(v.context, M_PI / 2);
            break;
        case 3:
            CGContextRotateCTM(v.context, M_PI / 6);
            break;
        case 4:
            CGContextConcatCTM(v.context, CGAffineTransformMake(1, 2, 3, 4, 5, 6));
            break;
        case 5:
            CGContextRotateCTM(v.context, M_PI);
            break;
        default:
            CGContextScaleCTM(v.context, -1, 1);
            break;
        }
        ctm_line("ctm", ops[op], v.context);
        probe_note("ctm", "case=%s user-to-device=%s", ops[op],
                   cg_transform(a, CGContextGetUserSpaceToDeviceSpaceTransform(v.context)));
        cg_canvas_free(&v);
    }

    v = canvas(8, 8);
    CGContextTranslateCTM(v.context, 10, 20);
    CGContextRotateCTM(v.context, M_PI / 6);
    CGContextScaleCTM(v.context, 2, 3);
    ctm_line("ctm", "convert-translate-10,20-rotate-pi/6-scale-2,3", v.context);
    probe_note("ctm", "case=convert-point-1,1 to-device=%s to-user=%s",
               cg_point(a, CGContextConvertPointToDeviceSpace(v.context, CGPointMake(1, 1))),
               cg_point(b, CGContextConvertPointToUserSpace(v.context, CGPointMake(1, 1))));
    probe_note("ctm", "case=convert-size-1,1 to-device=%s to-user=%s",
               cg_size(a, CGContextConvertSizeToDeviceSpace(v.context, CGSizeMake(1, 1))),
               cg_size(b, CGContextConvertSizeToUserSpace(v.context, CGSizeMake(1, 1))));
    probe_note("ctm", "case=convert-size--1,2 to-device=%s to-user=%s",
               cg_size(a, CGContextConvertSizeToDeviceSpace(v.context, CGSizeMake(-1, 2))),
               cg_size(b, CGContextConvertSizeToUserSpace(v.context, CGSizeMake(-1, 2))));
    probe_note("ctm", "case=convert-rect-0,0,2,1 to-device=%s to-user=%s",
               cg_rect(a, CGContextConvertRectToDeviceSpace(v.context, CGRectMake(0, 0, 2, 1))),
               cg_rect(b, CGContextConvertRectToUserSpace(v.context, CGRectMake(0, 0, 2, 1))));
    probe_note(
        "ctm", "case=convert-rect-0.3,0.3,0.2,0.2 to-device=%s to-user=%s",
        cg_rect(a, CGContextConvertRectToDeviceSpace(v.context, CGRectMake(0.3, 0.3, 0.2, 0.2))),
        cg_rect(b, CGContextConvertRectToUserSpace(v.context, CGRectMake(0.3, 0.3, 0.2, 0.2))));
    probe_note("ctm", "case=convert-null-rect to-device=%s to-user=%s",
               cg_rect(a, CGContextConvertRectToDeviceSpace(v.context, CGRectNull)),
               cg_rect(b, CGContextConvertRectToUserSpace(v.context, CGRectNull)));
    cg_canvas_free(&v);

    // Without a rotation: is a converted rect rounded to whole pixels?
    v = canvas(8, 8);
    CGContextScaleCTM(v.context, 2.5, 2.5);
    probe_note("ctm", "case=scale-2.5-rect-0.3,0.3,1,1 to-device=%s to-user=%s point-to-device=%s",
               cg_rect(a, CGContextConvertRectToDeviceSpace(v.context, CGRectMake(0.3, 0.3, 1, 1))),
               cg_rect(b, CGContextConvertRectToUserSpace(v.context, CGRectMake(0.3, 0.3, 1, 1))),
               cg_point(c, CGContextConvertPointToDeviceSpace(v.context, CGPointMake(0.3, 0.3))));
    cg_canvas_free(&v);

    for (which = 0; which < 6; which++)
        cg_child("ctm", "singular", ctm_singular);
}

// What one state item does to a drawing, read back as a number.
static long fill_byte(struct cg_canvas *c)
{
    cg_canvas_clear(c);
    CGContextFillRect(c->context, CGRectMake(0, 0, 0.75, 1));
    return c->bytes[7 * c->row];
}

static long stroke_sum(struct cg_canvas *c)
{
    unsigned pixels;
    unsigned long sum;
    cg_canvas_clear(c);
    CGContextBeginPath(c->context);
    CGContextMoveToPoint(c->context, 2, 2);
    CGContextAddLineToPoint(c->context, 6, 2);
    CGContextAddLineToPoint(c->context, 4, 6);
    CGContextStrokePath(c->context);
    count(c, &pixels, &sum);
    return (long)sum;
}

static long fill_over_full(struct cg_canvas *c)
{
    cg_canvas_clear(c);
    c->bytes[7 * c->row] = 0x80;
    CGContextFillRect(c->context, CGRectMake(0, 0, 1, 1));
    return c->bytes[7 * c->row];
}

static long filled_pixels(struct cg_canvas *c)
{
    unsigned pixels;
    unsigned long sum;
    cg_canvas_clear(c);
    CGContextFillRect(c->context, CGRectMake(3, 3, 2, 2));
    count(c, &pixels, &sum);
    return (long)pixels;
}

static long path_empty(struct cg_canvas *c)
{
    return CGContextIsPathEmpty(c->context);
}

static long interpolation(struct cg_canvas *c)
{
    return (long)CGContextGetInterpolationQuality(c->context);
}

static void set_fill_colour(CGContextRef context)
{
    CGContextSetGrayFillColor(context, 0, 0.25);
}

static void set_stroke_colour(CGContextRef context)
{
    CGContextSetGrayStrokeColor(context, 0, 0.25);
}

static void set_alpha(CGContextRef context)
{
    CGContextSetAlpha(context, 0.5);
}

static void set_line_width(CGContextRef context)
{
    CGContextSetLineWidth(context, 3);
}

static void set_line_cap(CGContextRef context)
{
    CGContextSetLineCap(context, kCGLineCapSquare);
}

static void set_line_join(CGContextRef context)
{
    CGContextSetLineJoin(context, kCGLineJoinBevel);
    CGContextSetLineWidth(context, 2);
}

static void set_miter_limit(CGContextRef context)
{
    CGContextSetMiterLimit(context, 1);
    CGContextSetLineWidth(context, 2);
}

static void set_dash(CGContextRef context)
{
    static const CGFloat lengths[] = {1, 1};
    CGContextSetLineDash(context, 0, lengths, 2);
}

static void set_blend(CGContextRef context)
{
    CGContextSetBlendMode(context, kCGBlendModeClear);
}

static void set_aliased(CGContextRef context)
{
    CGContextSetShouldAntialias(context, false);
}

static void set_allows_aliased(CGContextRef context)
{
    CGContextSetAllowsAntialiasing(context, false);
}

static void set_shadow(CGContextRef context)
{
    CGContextSetShadow(context, CGSizeMake(2, 2), 0);
}

static void set_path(CGContextRef context)
{
    CGContextAddRect(context, CGRectMake(1, 1, 2, 2));
}

static void set_interpolation(CGContextRef context)
{
    CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
}

static void set_flatness(CGContextRef context)
{
    CGContextSetFlatness(context, 100);
}

static long circle_sum(struct cg_canvas *c)
{
    unsigned pixels;
    unsigned long sum;
    cg_canvas_clear(c);
    CGContextAddEllipseInRect(c->context, CGRectMake(1, 1, 6, 6));
    CGContextStrokePath(c->context);
    count(c, &pixels, &sum);
    return (long)sum;
}

static void restore_nothing(void)
{
    struct cg_canvas c = canvas(8, 8);
    char text[256];

    CGContextTranslateCTM(c.context, 3, 4);
    CGContextSetAlpha(c.context, 0.5);
    CGContextClipToRect(c.context, CGRectMake(0, 0, 2, 2));
    CGContextRestoreGState(c.context);
    ctm_line("save", "restore-with-nothing-saved", c.context);
    probe_note("save", "case=restore-with-nothing-saved clip-box=%s",
               cg_rect(text, CGContextGetClipBoundingBox(c.context)));
    CGContextFillRect(c.context, CGRectMake(0, 0, 1, 1));
    cg_canvas_rows("save", "restore-with-nothing-saved-then-fill-0,0,1,1", &c);
    CGContextRestoreGState(c.context);
    CGContextRestoreGState(c.context);
    ctm_line("save", "three-restores-with-nothing-saved", c.context);
    cg_canvas_free(&c);
}

static void save(void)
{
    static const struct {
        const char *name;
        void (*set)(CGContextRef);
        long (*measure)(struct cg_canvas *);
    } items[] = {{"fill-colour-by-fill-byte", set_fill_colour, fill_byte},
                 {"stroke-colour-by-stroke-sum", set_stroke_colour, stroke_sum},
                 {"alpha-by-fill-byte", set_alpha, fill_byte},
                 {"line-width-by-stroke-sum", set_line_width, stroke_sum},
                 {"line-cap-by-stroke-sum", set_line_cap, stroke_sum},
                 {"line-join-by-stroke-sum", set_line_join, stroke_sum},
                 {"miter-limit-by-stroke-sum", set_miter_limit, stroke_sum},
                 {"line-dash-by-stroke-sum", set_dash, stroke_sum},
                 {"blend-mode-by-fill-over-0x80", set_blend, fill_over_full},
                 {"should-antialias-by-fill-byte", set_aliased, fill_byte},
                 {"allows-antialiasing-by-fill-byte", set_allows_aliased, fill_byte},
                 {"shadow-by-filled-pixel-count", set_shadow, filled_pixels},
                 {"flatness-by-circle-stroke-sum", set_flatness, circle_sum},
                 {"path-by-is-path-empty", set_path, path_empty},
                 {"interpolation-quality-by-getter", set_interpolation, interpolation}};
    char a[256], b[256], c[256];

    cg_child("save", "restore-with-nothing-saved", restore_nothing);

    struct cg_canvas v = canvas(8, 8);
    for (int i = 0; i < 1000; i++) {
        CGContextSaveGState(v.context);
        CGContextTranslateCTM(v.context, 1, 0);
    }
    ctm_line("save", "1000-saves-each-translate-1,0", v.context);
    for (int i = 0; i < 1000; i++)
        CGContextRestoreGState(v.context);
    ctm_line("save", "1000-restores", v.context);
    cg_canvas_free(&v);

    // before: a new context; inside: after a save and the change; after: after the
    // restore. The fill is the rect (0,0,0.75,1), read at px=0,7 of an 8x8 canvas.
    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
        long before, inside, after;
        v = canvas(8, 8);
        before = items[i].measure(&v);
        CGContextSaveGState(v.context);
        items[i].set(v.context);
        inside = items[i].measure(&v);
        CGContextRestoreGState(v.context);
        after = items[i].measure(&v);
        probe_note("save", "case=%s before=%ld inside=%ld after=%ld", items[i].name, before, inside,
                   after);
        cg_canvas_free(&v);
    }

    // A path begun before the save and added to inside it.
    v = canvas(8, 8);
    CGContextMoveToPoint(v.context, 1, 1);
    CGContextAddLineToPoint(v.context, 5, 1);
    CGContextSaveGState(v.context);
    CGContextAddLineToPoint(v.context, 5, 5);
    CGContextRestoreGState(v.context);
    path_line("save", "path-begun-before-save-extended-inside", v.context);
    CGContextBeginPath(v.context);
    CGContextSaveGState(v.context);
    CGContextAddRect(v.context, CGRectMake(1, 1, 2, 2));
    CGContextSaveGState(v.context);
    CGContextBeginPath(v.context);
    CGContextRestoreGState(v.context);
    probe_note("save", "case=path-emptied-inside-save-then-restore empty=%d",
               CGContextIsPathEmpty(v.context));
    CGContextRestoreGState(v.context);
    cg_canvas_free(&v);

    v = canvas(8, 8);
    cg_transform(a, CGContextGetCTM(v.context));
    CGContextSaveGState(v.context);
    CGContextTranslateCTM(v.context, 3, 4);
    cg_transform(b, CGContextGetCTM(v.context));
    CGContextRestoreGState(v.context);
    probe_note("save", "case=ctm before=%s inside=%s after=%s", a, b,
               cg_transform(c, CGContextGetCTM(v.context)));

    cg_rect(a, CGContextGetClipBoundingBox(v.context));
    CGContextSaveGState(v.context);
    CGContextClipToRect(v.context, CGRectMake(1, 2, 3, 4));
    cg_rect(b, CGContextGetClipBoundingBox(v.context));
    CGContextRestoreGState(v.context);
    probe_note("save", "case=clip-box before=%s inside=%s after=%s", a, b,
               cg_rect(c, CGContextGetClipBoundingBox(v.context)));

    cg_transform(a, CGContextGetTextMatrix(v.context));
    CGContextSaveGState(v.context);
    CGContextSetTextMatrix(v.context, CGAffineTransformMake(2, 0, 0, 3, 4, 5));
    cg_transform(b, CGContextGetTextMatrix(v.context));
    CGContextRestoreGState(v.context);
    probe_note("save", "case=text-matrix before=%s inside=%s after=%s", a, b,
               cg_transform(c, CGContextGetTextMatrix(v.context)));
    CGContextSetTextMatrix(v.context, CGAffineTransformIdentity);

    cg_point(a, CGContextGetTextPosition(v.context));
    CGContextSaveGState(v.context);
    CGContextSetTextPosition(v.context, 6, 7);
    cg_point(b, CGContextGetTextPosition(v.context));
    CGContextRestoreGState(v.context);
    probe_note("save", "case=text-position before=%s inside=%s after=%s", a, b,
               cg_point(c, CGContextGetTextPosition(v.context)));

    // Does the text position live in the text matrix?
    CGContextSetTextMatrix(v.context, CGAffineTransformMake(2, 0, 0, 3, 4, 5));
    cg_point(a, CGContextGetTextPosition(v.context));
    CGContextSetTextPosition(v.context, 6, 7);
    probe_note("save",
               "case=text-position-after-set-text-matrix-2,0,0,3,4,5 position=%s "
               "matrix-after-set-text-position-6,7=%s",
               a, cg_transform(b, CGContextGetTextMatrix(v.context)));
    cg_canvas_free(&v);
}

static CGImageRef one_pixel_image(void)
{
    static const uint8_t gray[1] = {128};
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, gray, 1, NULL);
    CGColorSpaceRef space = CGColorSpaceCreateDeviceGray();
    CGImageRef image = CGImageCreate(1, 1, 8, 8, 1, space, (CGBitmapInfo)kCGImageAlphaNone,
                                     provider, NULL, false, kCGRenderingIntentDefault);
    CGColorSpaceRelease(space);
    CGDataProviderRelease(provider);
    return image;
}

static void path(void)
{
    static const char *const after[] = {"begin-path",
                                        "nothing",
                                        "fill-path",
                                        "eo-fill-path",
                                        "stroke-path",
                                        "clip",
                                        "eo-clip",
                                        "draw-path-fill",
                                        "draw-path-fill-stroke",
                                        "fill-rect",
                                        "fill-rects",
                                        "stroke-rect",
                                        "stroke-rect-with-width",
                                        "clear-rect",
                                        "fill-ellipse-in-rect",
                                        "stroke-ellipse-in-rect",
                                        "stroke-line-segments",
                                        "clip-to-rect",
                                        "clip-to-rects",
                                        "draw-image",
                                        "clip-to-mask",
                                        "replace-path-with-stroked-path",
                                        "save-restore",
                                        "translate-ctm",
                                        "path-contains-point",
                                        "reset-clip"};
    static const CGPoint two[] = {{1, 6}, {6, 6}};
    char a[256], name[96];
    CGRect other = CGRectMake(5, 5, 2, 2);
    CGImageRef image = one_pixel_image();
    struct cg_canvas c = canvas(8, 8);

    // A rect added under the identity CTM, read back under scale 2.
    CGContextAddRect(c.context, CGRectMake(1, 1, 2, 2));
    path_line("path", "rect-1,1,2,2-identity", c.context);
    CGContextScaleCTM(c.context, 2, 2);
    path_line("path", "rect-1,1,2,2-then-scale-2", c.context);
    for (int i = 0; i < 5; i++) {
        static const double at[] = {0.75, 1.25, 2.5, 4, 5};
        probe_note("path", "case=rect-1,1,2,2-then-scale-2 point=%g,%g contains-fill=%d", at[i],
                   at[i],
                   CGContextPathContainsPoint(c.context, CGPointMake(at[i], at[i]), kCGPathFill));
    }
    CGContextAddRect(c.context, CGRectMake(1, 1, 2, 2));
    path_line("path", "second-rect-1,1,2,2-added-under-scale-2", c.context);
    CGContextFillPath(c.context);
    cg_canvas_rows("path", "both-rects-filled-under-scale-2", &c);
    cg_canvas_free(&c);

    // A path built under a rotation.
    c = canvas(8, 8);
    CGContextRotateCTM(c.context, M_PI / 2);
    CGContextMoveToPoint(c.context, 1, -1);
    CGContextAddLineToPoint(c.context, 3, -1);
    path_line("path", "line-1,-1-to-3,-1-under-rotate-pi/2", c.context);
    CGContextRotateCTM(c.context, -M_PI / 2);
    path_line("path", "line-1,-1-to-3,-1-rotation-undone", c.context);
    cg_canvas_free(&c);

    // Where does a line go after a close?
    c = canvas(8, 8);
    CGContextMoveToPoint(c.context, 1, 1);
    CGContextAddLineToPoint(c.context, 3, 1);
    CGContextAddLineToPoint(c.context, 3, 3);
    CGContextClosePath(c.context);
    path_line("path", "after-close", c.context);
    CGContextAddLineToPoint(c.context, 5, 5);
    path_line("path", "line-after-close", c.context);
    CGContextBeginPath(c.context);
    CGContextMoveToPoint(c.context, 1, 1);
    path_line("path", "move-only", c.context);
    CGContextMoveToPoint(c.context, 2, 2);
    path_line("path", "move-twice", c.context);
    CGContextBeginPath(c.context);
    CGContextAddRect(c.context, CGRectMake(5, 6, -2, -3));
    path_line("path", "add-rect-5,6,-2,-3", c.context);
    CGContextBeginPath(c.context);
    CGContextAddEllipseInRect(c.context, CGRectMake(1, 1, 4, 2));
    path_line("path", "add-ellipse-in-rect-1,1,4,2", c.context);
    CGContextBeginPath(c.context);
    CGContextAddArc(c.context, 4, 4, 2, 0, M_PI / 2, 0);
    path_line("path", "add-arc-4,4-r2-0-to-pi/2-clockwise-0", c.context);
    CGContextBeginPath(c.context);
    CGContextAddArc(c.context, 4, 4, 2, 0, M_PI / 2, 1);
    path_line("path", "add-arc-4,4-r2-0-to-pi/2-clockwise-1", c.context);
    CGContextBeginPath(c.context);
    CGContextMoveToPoint(c.context, 1, 1);
    CGContextAddArcToPoint(c.context, 5, 1, 5, 5, 2);
    path_line("path", "move-1,1-arc-to-point-5,1-5,5-r2", c.context);
    CGContextBeginPath(c.context);
    CGContextMoveToPoint(c.context, 1, 1);
    CGContextAddQuadCurveToPoint(c.context, 3, 5, 5, 1);
    path_line("path", "move-1,1-quad-3,5-5,1", c.context);
    cg_canvas_free(&c);

    // Is the triangle (1,1) (5,1) (3,5) without a close still the path after each call?
    for (int op = 0; op < (int)(sizeof(after) / sizeof(after[0])); op++) {
        c = canvas(8, 8);
        CGContextBeginPath(c.context);
        CGContextMoveToPoint(c.context, 1, 1);
        CGContextAddLineToPoint(c.context, 5, 1);
        CGContextAddLineToPoint(c.context, 3, 5);
        switch (op) {
        case 0:
            CGContextBeginPath(c.context);
            break;
        case 1:
            break;
        case 2:
            CGContextFillPath(c.context);
            break;
        case 3:
            CGContextEOFillPath(c.context);
            break;
        case 4:
            CGContextStrokePath(c.context);
            break;
        case 5:
            CGContextClip(c.context);
            break;
        case 6:
            CGContextEOClip(c.context);
            break;
        case 7:
            CGContextDrawPath(c.context, kCGPathFill);
            break;
        case 8:
            CGContextDrawPath(c.context, kCGPathFillStroke);
            break;
        case 9:
            CGContextFillRect(c.context, other);
            break;
        case 10:
            CGContextFillRects(c.context, &other, 1);
            break;
        case 11:
            CGContextStrokeRect(c.context, other);
            break;
        case 12:
            CGContextStrokeRectWithWidth(c.context, other, 1);
            break;
        case 13:
            CGContextClearRect(c.context, other);
            break;
        case 14:
            CGContextFillEllipseInRect(c.context, other);
            break;
        case 15:
            CGContextStrokeEllipseInRect(c.context, other);
            break;
        case 16:
            CGContextStrokeLineSegments(c.context, two, 2);
            break;
        case 17:
            CGContextClipToRect(c.context, other);
            break;
        case 18:
            CGContextClipToRects(c.context, &other, 1);
            break;
        case 19:
            CGContextDrawImage(c.context, other, image);
            break;
        case 20:
            CGContextClipToMask(c.context, other, image);
            break;
        case 21:
            CGContextReplacePathWithStrokedPath(c.context);
            break;
        case 22:
            CGContextSaveGState(c.context);
            CGContextRestoreGState(c.context);
            break;
        case 23:
            CGContextTranslateCTM(c.context, 1, 1);
            break;
        case 24:
            (void)CGContextPathContainsPoint(c.context, CGPointMake(3, 2), kCGPathFill);
            break;
        default:
            CGContextResetClip(c.context);
            break;
        }
        snprintf(name, sizeof(name), "after-%s", after[op]);
        if (op == 21) {
            // The stroked outline is long: its box and its element count only.
            CGPathRef copy = CGContextCopyPath(c.context);
            probe_note("path", "case=%s empty=%d box=%s copy=%s", name,
                       CGContextIsPathEmpty(c.context),
                       cg_rect(a, CGContextGetPathBoundingBox(c.context)), copy ? "path" : "null");
            CGPathRelease(copy);
        }
        else {
            path_line("path", name, c.context);
        }
        // What does a fill after the call paint: the old path, or nothing?
        cg_canvas_clear(&c);
        CGContextFillPath(c.context);
        {
            unsigned pixels;
            unsigned long sum;
            count(&c, &pixels, &sum);
            probe_note("path", "case=%s then-fill-path pixels=%u sum=%lu", name, pixels, sum);
        }
        cg_canvas_free(&c);
    }
    CGImageRelease(image);
}

static void no_point(void)
{
    static const char *const names[] = {"add-line-to-point",
                                        "add-curve-to-point",
                                        "add-quad-curve-to-point",
                                        "add-arc-to-point",
                                        "close-path",
                                        "add-arc",
                                        "add-lines-2",
                                        "add-lines-count-0",
                                        "add-line-after-begin-path",
                                        "close-twice-after-move",
                                        "add-rects-count-0",
                                        "add-null-path"};
    static const CGPoint two[] = {{1, 2}, {3, 4}};
    char name[96];
    struct cg_canvas c = canvas(8, 8);

    switch (which) {
    case 0:
        CGContextAddLineToPoint(c.context, 3, 4);
        break;
    case 1:
        CGContextAddCurveToPoint(c.context, 1, 2, 3, 4, 5, 6);
        break;
    case 2:
        CGContextAddQuadCurveToPoint(c.context, 1, 2, 3, 4);
        break;
    case 3:
        CGContextAddArcToPoint(c.context, 5, 1, 5, 5, 2);
        break;
    case 4:
        CGContextClosePath(c.context);
        break;
    case 5:
        CGContextAddArc(c.context, 4, 4, 2, 0, M_PI, 0);
        break;
    case 6:
        CGContextAddLines(c.context, two, 2);
        break;
    case 7:
        CGContextAddLines(c.context, two, 0);
        break;
    case 8:
        CGContextMoveToPoint(c.context, 1, 1);
        CGContextBeginPath(c.context);
        CGContextAddLineToPoint(c.context, 3, 4);
        break;
    case 9:
        CGContextMoveToPoint(c.context, 1, 1);
        CGContextClosePath(c.context);
        CGContextClosePath(c.context);
        break;
    case 10:
        CGContextAddRects(c.context, NULL, 0);
        break;
    default:
        CGContextAddPath(c.context, NULL);
        break;
    }
    snprintf(name, sizeof(name), "%s", names[which]);
    path_line("no-point", name, c.context);
    cg_canvas_free(&c);
}

static void fill_empty(void)
{
    static const char *const names[] = {"fill-path",
                                        "eo-fill-path",
                                        "stroke-path",
                                        "draw-path-fill",
                                        "draw-path-stroke",
                                        "draw-path-fill-stroke",
                                        "clip",
                                        "eo-clip",
                                        "replace-path-with-stroked-path",
                                        "fill-path-after-move-only",
                                        "stroke-path-after-move-only"};
    struct cg_canvas c = canvas(4, 4);
    struct cg_canvas d = canvas(4, 4);
    unsigned pixels;
    unsigned long sum;

    memset(c.bytes, 0x40, 16);
    memset(d.bytes, 0x40, 16);
    CGContextSetLineWidth(c.context, 2);
    switch (which) {
    case 0:
        CGContextFillPath(c.context);
        break;
    case 1:
        CGContextEOFillPath(c.context);
        break;
    case 2:
        CGContextStrokePath(c.context);
        break;
    case 3:
        CGContextDrawPath(c.context, kCGPathFill);
        break;
    case 4:
        CGContextDrawPath(c.context, kCGPathStroke);
        break;
    case 5:
        CGContextDrawPath(c.context, kCGPathFillStroke);
        break;
    case 6:
        CGContextClip(c.context);
        break;
    case 7:
        CGContextEOClip(c.context);
        break;
    case 8:
        CGContextReplacePathWithStrokedPath(c.context);
        break;
    case 9:
        CGContextMoveToPoint(c.context, 2, 2);
        CGContextFillPath(c.context);
        break;
    default:
        CGContextMoveToPoint(c.context, 2, 2);
        CGContextStrokePath(c.context);
        break;
    }
    probe_note("fill-empty", "case=%s returned=1 pixels-changed=%d path-empty-after=%d",
               names[which], !same(&c, &d), CGContextIsPathEmpty(c.context));
    // A fill of everything afterwards: 16 pixels at 255 unless something is clipped.
    cg_canvas_clear(&c);
    CGContextFillRect(c.context, CGRectMake(0, 0, 4, 4));
    count(&c, &pixels, &sum);
    probe_note("fill-empty", "case=%s then-fill-all pixels=%u sum=%lu", names[which], pixels, sum);
    cg_canvas_free(&c);
    cg_canvas_free(&d);
}

static void pixel(const char *name, struct cg_canvas *c)
{
    char text[9];
    cg_canvas_clear(c);
    CGContextFillRect(c->context, CGRectMake(0, 0, 1, 1));
    probe_note("colors", "case=%s rgba=%s", name, cg_hex(text, c->bytes, 4));
}

static void no_space(void)
{
    static const CGFloat five[] = {0.5, 0.25, 0.75, 1, 1};
    struct cg_canvas c = cg_canvas_rgba(1, 1);
    CGContextSetFillColor(c.context, five);
    pixel("set-fill-color-0.5,0.25,0.75,1,1-without-space", &c);
    cg_canvas_free(&c);
}

static void polyline(struct cg_canvas *c)
{
    CGContextBeginPath(c->context);
    CGContextMoveToPoint(c->context, 3, 3);
    CGContextAddLineToPoint(c->context, 8, 13);
    CGContextAddLineToPoint(c->context, 13, 3);
    CGContextStrokePath(c->context);
}

// Two arms of length 12 that meet at (12,4) with the interior angle `degrees`.
static void corner(CGContextRef context, double degrees)
{
    double half = degrees * M_PI / 360;
    CGContextBeginPath(context);
    CGContextMoveToPoint(context, 12 - 12 * sin(half), 4 + 12 * cos(half));
    CGContextAddLineToPoint(context, 12, 4);
    CGContextAddLineToPoint(context, 12 + 12 * sin(half), 4 + 12 * cos(half));
    CGContextStrokePath(context);
}

static void colors(void)
{
    static const CGFloat rgb[] = {0.5, 0.25, 0.75, 1};
    static const CGFloat rgb_half[] = {0.5, 0.25, 0.75, 0.5};
    static const CGFloat gray[] = {0.5, 1};
    static const CGFloat cmyk[] = {0.5, 0.25, 0.75, 0.1, 1};
    char text[64];
    struct cg_canvas c = cg_canvas_rgba(1, 1);
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef device_rgb = CGColorSpaceCreateDeviceRGB();
    CGColorSpaceRef device_gray = CGColorSpaceCreateDeviceGray();
    CGColorSpaceRef gray22 = CGColorSpaceCreateWithName(kCGColorSpaceGenericGrayGamma2_2);
    CGColorSpaceRef device_cmyk = CGColorSpaceCreateDeviceCMYK();
    CGColorRef color;

    // The canvas is sRGB; every case fills one pixel and prints R, G, B, A.
    pixel("default-fill-colour", &c);
    cg_canvas_clear(&c);
    CGContextSetLineWidth(c.context, 4);
    CGContextMoveToPoint(c.context, 0, 0.5);
    CGContextAddLineToPoint(c.context, 1, 0.5);
    CGContextStrokePath(c.context);
    probe_note("colors", "case=default-stroke-colour rgba=%s", cg_hex(text, c.bytes, 4));

    CGContextSetRGBFillColor(c.context, 0.5, 0.25, 0.75, 1);
    pixel("set-rgb-fill-color-0.5,0.25,0.75,1", &c);
    CGContextSetRGBFillColor(c.context, 0.5, 0.25, 0.75, 0.5);
    pixel("set-rgb-fill-color-0.5,0.25,0.75,0.5", &c);

    CGContextSetFillColorSpace(c.context, srgb);
    pixel("after-set-fill-color-space-srgb-alone", &c);
    CGContextSetFillColor(c.context, rgb);
    pixel("space-srgb-set-fill-color-0.5,0.25,0.75,1", &c);
    CGContextSetFillColor(c.context, rgb_half);
    pixel("space-srgb-set-fill-color-0.5,0.25,0.75,0.5", &c);

    CGContextSetFillColorSpace(c.context, device_rgb);
    pixel("after-set-fill-color-space-device-rgb-alone", &c);
    CGContextSetFillColor(c.context, rgb);
    pixel("space-device-rgb-set-fill-color-0.5,0.25,0.75,1", &c);

    color = CGColorCreate(srgb, rgb);
    CGContextSetFillColorWithColor(c.context, color);
    pixel("set-fill-color-with-color-srgb-0.5,0.25,0.75,1", &c);
    CGColorRelease(color);
    color = CGColorCreate(device_rgb, rgb);
    CGContextSetFillColorWithColor(c.context, color);
    pixel("set-fill-color-with-color-device-rgb-0.5,0.25,0.75,1", &c);
    CGColorRelease(color);
    color = CGColorCreateGenericRGB(0.5, 0.25, 0.75, 1);
    CGContextSetFillColorWithColor(c.context, color);
    pixel("set-fill-color-with-color-generic-rgb-0.5,0.25,0.75,1", &c);
    CGColorRelease(color);

    CGContextSetGrayFillColor(c.context, 0.5, 1);
    pixel("set-gray-fill-color-0.5,1", &c);
    CGContextSetGrayFillColor(c.context, 0.5, 0.5);
    pixel("set-gray-fill-color-0.5,0.5", &c);
    CGContextSetFillColorSpace(c.context, device_gray);
    pixel("after-set-fill-color-space-device-gray-alone", &c);
    CGContextSetFillColor(c.context, gray);
    pixel("space-device-gray-set-fill-color-0.5,1", &c);
    CGContextSetFillColorSpace(c.context, gray22);
    CGContextSetFillColor(c.context, gray);
    pixel("space-generic-gray-gamma-2.2-set-fill-color-0.5,1", &c);

    CGContextSetCMYKFillColor(c.context, 0.5, 0.25, 0.75, 0.1, 1);
    pixel("set-cmyk-fill-color-0.5,0.25,0.75,0.1,1", &c);
    CGContextSetFillColorSpace(c.context, device_cmyk);
    pixel("after-set-fill-color-space-device-cmyk-alone", &c);
    CGContextSetFillColor(c.context, cmyk);
    pixel("space-device-cmyk-set-fill-color-0.5,0.25,0.75,0.1,1", &c);
    CGContextSetCMYKFillColor(c.context, 0, 0, 0, 1, 1);
    pixel("set-cmyk-fill-color-0,0,0,1,1", &c);
    CGContextSetCMYKFillColor(c.context, 1, 0, 0, 0, 1);
    pixel("set-cmyk-fill-color-1,0,0,0,1", &c);

    // Components outside 0 .. 1.
    CGContextSetRGBFillColor(c.context, 1.5, -0.5, 0.5, 1);
    pixel("set-rgb-fill-color-1.5,-0.5,0.5,1", &c);
    CGContextSetRGBFillColor(c.context, 0.5, 0.5, 0.5, 2);
    pixel("set-rgb-fill-color-0.5,0.5,0.5,2", &c);
    CGContextSetRGBFillColor(c.context, 0.5, 0.5, 0.5, -1);
    pixel("set-rgb-fill-color-0.5,0.5,0.5,-1", &c);

    CGColorSpaceRelease(srgb);
    CGColorSpaceRelease(device_rgb);
    CGColorSpaceRelease(device_gray);
    CGColorSpaceRelease(gray22);
    CGColorSpaceRelease(device_cmyk);
    cg_canvas_free(&c);
    cg_child("colors", "set-fill-color-without-space", no_space);

    // An alpha-only canvas with nothing set at all: what do a fill and a stroke store?
    struct cg_canvas a = cg_canvas_alpha(16, 16);
    struct cg_canvas b = cg_canvas_alpha(16, 16);
    CGContextFillRect(a.context, CGRectMake(0, 0, 1, 1));
    probe_note("colors", "case=alpha-only-default-fill byte=%u px=0,15",
               (unsigned)a.bytes[15 * 16]);
    cg_canvas_clear(&a);
    polyline(&a);
    cg_canvas_rows("colors", "default-stroke-polyline-3,3-8,13-13,3", &a);

    static const struct {
        const char *name;
        double width, limit;
        CGLineCap cap;
        CGLineJoin join;
    } guesses[] = {{"w1-butt-miter-limit10", 1, 10, kCGLineCapButt, kCGLineJoinMiter},
                   {"w1-butt-miter-limit4", 1, 4, kCGLineCapButt, kCGLineJoinMiter},
                   {"w1-butt-bevel", 1, 10, kCGLineCapButt, kCGLineJoinBevel},
                   {"w1-butt-round", 1, 10, kCGLineCapButt, kCGLineJoinRound},
                   {"w1-square-miter-limit10", 1, 10, kCGLineCapSquare, kCGLineJoinMiter},
                   {"w1-round-miter-limit10", 1, 10, kCGLineCapRound, kCGLineJoinMiter},
                   {"w2-butt-miter-limit10", 2, 10, kCGLineCapButt, kCGLineJoinMiter}};
    for (size_t i = 0; i < sizeof(guesses) / sizeof(guesses[0]); i++) {
        cg_canvas_clear(&b);
        CGContextSetGrayStrokeColor(b.context, 0, 1);
        CGContextSetLineWidth(b.context, guesses[i].width);
        CGContextSetMiterLimit(b.context, guesses[i].limit);
        CGContextSetLineCap(b.context, guesses[i].cap);
        CGContextSetLineJoin(b.context, guesses[i].join);
        polyline(&b);
        probe_note("colors", "case=default-stroke-against-%s equal=%d", guesses[i].name,
                   same(&a, &b));
    }
    cg_canvas_free(&a);
    cg_canvas_free(&b);

    // The default miter limit: corners on both sides of 2 * asin(1/10) = 11.478 degrees,
    // width 4, with nothing set and with the limit set to 10.
    a = canvas(24, 24);
    b = canvas(24, 24);
    for (int i = 0; i < 6; i++) {
        static const double angles[] = {11, 11.4, 11.47, 11.49, 11.6, 12};
        unsigned pixels, pixels10;
        unsigned long sum, sum10;
        cg_canvas_clear(&a);
        cg_canvas_clear(&b);
        CGContextSetLineWidth(a.context, 4);
        corner(a.context, angles[i]);
        CGContextSetLineWidth(b.context, 4);
        CGContextSetMiterLimit(b.context, 10);
        corner(b.context, angles[i]);
        count(&a, &pixels, &sum);
        count(&b, &pixels10, &sum10);
        probe_note("colors",
                   "case=default-miter-deg%g pixels=%u sum=%lu limit10-pixels=%u limit10-sum=%lu "
                   "equal=%d",
                   angles[i], pixels, sum, pixels10, sum10, same(&a, &b));
    }
    cg_canvas_free(&a);
    cg_canvas_free(&b);
}

static const double alphas[] = {
    0.5, 1, 2, 1.5, 1.0001, -1, -0.5, 0, (double)NAN, (double)INFINITY, -(double)INFINITY};

static void alpha_case(void)
{
    char text[32];
    struct cg_canvas c = canvas(2, 1);

    CGContextSetAlpha(c.context, alphas[which]);
    CGContextFillRect(c.context, CGRectMake(0, 0, 1, 1));
    // A second fill with a colour alpha of one half under the same context alpha.
    CGContextSetGrayFillColor(c.context, 0, 0.5);
    CGContextFillRect(c.context, CGRectMake(1, 0, 1, 1));
    probe_note("alpha", "case=set-alpha-%s byte=%u with-colour-alpha-half=%u px=0,0 px-half=1,0",
               cg_num(text, alphas[which]), (unsigned)c.bytes[0], (unsigned)c.bytes[1]);
    cg_canvas_free(&c);
}

static void alpha(void)
{
    for (which = 0; which < (int)(sizeof(alphas) / sizeof(alphas[0])); which++)
        cg_child("alpha", "set-alpha", alpha_case);
}

static void page(void)
{
    CGRect box = CGRectMake(0, 0, 4, 4);
    struct cg_canvas c = canvas(8, 8);
    struct cg_canvas d = canvas(8, 8);

    CGContextFillRect(c.context, CGRectMake(1.5, 1.5, 4, 4));
    CGContextFillRect(d.context, CGRectMake(1.5, 1.5, 4, 4));
    CGContextTranslateCTM(c.context, 1, 1);
    if (which == 0) {
        CGContextBeginPage(c.context, NULL);
        probe_note("flush", "case=begin-page-null equal=%d", same(&c, &d));
        CGContextEndPage(c.context);
        probe_note("flush", "case=end-page-after-begin-page-null equal=%d", same(&c, &d));
    }
    else if (which == 1) {
        CGContextBeginPage(c.context, &box);
        probe_note("flush", "case=begin-page-box-0,0,4,4 equal=%d", same(&c, &d));
        CGContextEndPage(c.context);
        probe_note("flush", "case=end-page-after-begin-page-box equal=%d", same(&c, &d));
    }
    else {
        CGContextEndPage(c.context);
        probe_note("flush", "case=end-page-without-begin-page equal=%d", same(&c, &d));
    }
    ctm_line("flush",
             which == 0   ? "ctm-translate-1,1-after-page-null"
             : which == 1 ? "ctm-translate-1,1-after-page-box"
                          : "ctm-translate-1,1-after-end-page-alone",
             c.context);
    cg_canvas_free(&c);
    cg_canvas_free(&d);
}

static void flush(void)
{
    struct cg_canvas c = canvas(8, 8);
    struct cg_canvas d = canvas(8, 8);

    CGContextFillRect(c.context, CGRectMake(1.5, 1.5, 4, 4));
    CGContextFillRect(d.context, CGRectMake(1.5, 1.5, 4, 4));
    CGContextFlush(c.context);
    probe_note("flush", "case=flush equal=%d", same(&c, &d));
    CGContextSynchronize(c.context);
    probe_note("flush", "case=synchronize equal=%d", same(&c, &d));
    // A path across a flush.
    CGContextAddRect(c.context, CGRectMake(1, 1, 2, 2));
    CGContextFlush(c.context);
    CGContextSynchronize(c.context);
    probe_note("flush", "case=path-across-flush-and-synchronize empty=%d",
               CGContextIsPathEmpty(c.context));
    cg_canvas_free(&c);
    cg_canvas_free(&d);

    for (which = 0; which < 3; which++)
        cg_child("flush", "page", page);
}

static void type(void)
{
    char text[256];
    struct cg_canvas c = canvas(2, 2);
    CFStringRef description = CFCopyTypeIDDescription(CGContextGetTypeID());

    probe_note("type", "case=type-id-description text=%s",
               cg_string(text, sizeof(text), description));
    if (description != NULL)
        CFRelease(description);
    probe_note("type", "case=retain-count-after-create count=%ld",
               (long)CFGetRetainCount(c.context));
    CGContextRef again = CGContextRetain(c.context);
    probe_note("type", "case=retain-count-after-retain count=%ld returned=%s",
               (long)CFGetRetainCount(c.context), again == c.context ? "same" : "different");
    CGContextRelease(again);
    probe_note("type", "case=retain-count-after-release count=%ld",
               (long)CFGetRetainCount(c.context));
    CGContextSaveGState(c.context);
    probe_note("type", "case=retain-count-after-save count=%ld", (long)CFGetRetainCount(c.context));
    CGContextRestoreGState(c.context);
    cg_canvas_free(&c);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    ctm();
    save();
    path();
    for (which = 0; which < 12; which++)
        cg_child("no-point", "no-current-point", no_point);
    for (which = 0; which < 11; which++)
        cg_child("fill-empty", "no-current-path", fill_empty);
    colors();
    alpha();
    flush();
    type();
    return 0;
}
