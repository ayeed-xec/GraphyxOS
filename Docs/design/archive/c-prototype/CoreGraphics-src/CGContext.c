/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The CPU rasteriser. Device space is the bitmap: origin top-left, +y down,
 * pixel centres at (x + 0.5, y + 0.5). A fill is a scanline pass over each
 * subpath polygon; a stroke is each segment expanded to a quad and filled, plus
 * a square cap at every vertex. No anti-aliasing yet: the renderer's target is
 * AppKit's rectilinear controls, and T4 adds a coverage mask with the GPU path.
 */

#include <CoreGraphics/CoreGraphics.h>

#include <System/surface.h>

#define CG_MAX_POINTS 4096
#define CG_MAX_SUBPATHS 64
#define CG_MAX_STACK 16

typedef struct CGState {
    CGAffineTransform ctm;
    CGRect clip;
    CGColorRef fill;
    CGColorRef stroke;
    CGFloat lineWidth;
} CGState;

struct CGContext {
    CGImageRef image;
    CGState state;
    CGState stack[CG_MAX_STACK];
    int depth;

    CGPoint points[CG_MAX_POINTS];
    size_t count;
    size_t subpathStart[CG_MAX_SUBPATHS];
    size_t subpathCount;
};

static CGColorRef defaultFill;
static CGColorRef defaultStroke;

static CGColorRef color_or(CGColorRef color, bool fill)
{
    if (color != NULL)
        return color;
    if (fill) {
        if (defaultFill == NULL)
            defaultFill = CGColorCreateRGBA(0, 0, 0, 1);
        return defaultFill;
    }
    if (defaultStroke == NULL)
        defaultStroke = CGColorCreateRGBA(0, 0, 0, 1);
    return defaultStroke;
}

CGContextRef CGContextCreate(CGImageRef image)
{
    if (image == NULL)
        return NULL;
    CGContextRef context = calloc(1, sizeof *context);
    if (context == NULL)
        return NULL;
    context->image = image;
    context->state.ctm = CGAffineTransformIdentity();
    context->state.clip =
        CGRectMake(0, 0, (CGFloat)CGImageGetWidth(image), (CGFloat)CGImageGetHeight(image));
    context->state.fill = NULL;
    context->state.stroke = NULL;
    context->state.lineWidth = 1;
    return context;
}

void CGContextRelease(CGContextRef context)
{
    if (context != NULL)
        free(context);
}

CGImageRef CGContextGetImage(CGContextRef c)
{
    return c ? c->image : NULL;
}
size_t CGContextGetWidth(CGContextRef c)
{
    return c ? CGImageGetWidth(c->image) : 0;
}
size_t CGContextGetHeight(CGContextRef c)
{
    return c ? CGImageGetHeight(c->image) : 0;
}

void CGContextSaveGState(CGContextRef c)
{
    if (c == NULL || c->depth == CG_MAX_STACK)
        return;
    c->stack[c->depth++] = c->state;
}

void CGContextRestoreGState(CGContextRef c)
{
    if (c == NULL || c->depth == 0)
        return;
    c->state = c->stack[--c->depth];
}

void CGContextSetFillColor(CGContextRef c, CGColorRef color)
{
    if (c != NULL)
        c->state.fill = color;
}

void CGContextSetStrokeColor(CGContextRef c, CGColorRef color)
{
    if (c != NULL)
        c->state.stroke = color;
}

void CGContextSetFillRGBColor(CGContextRef c, CGFloat r, CGFloat g, CGFloat b, CGFloat a)
{
    CGContextSetFillColor(c, CGColorCreateRGBA(r, g, b, a));
}

void CGContextSetStrokeRGBColor(CGContextRef c, CGFloat r, CGFloat g, CGFloat b, CGFloat a)
{
    CGContextSetStrokeColor(c, CGColorCreateRGBA(r, g, b, a));
}

void CGContextSetLineWidth(CGContextRef c, CGFloat width)
{
    if (c != NULL)
        c->state.lineWidth = width < 0 ? 0 : width;
}

CGFloat CGContextGetLineWidth(CGContextRef c)
{
    return c ? c->state.lineWidth : 0;
}

CGAffineTransform CGContextGetCTM(CGContextRef c)
{
    return c ? c->state.ctm : CGAffineTransformIdentity();
}

void CGContextConcatCTM(CGContextRef c, CGAffineTransform t)
{
    if (c != NULL)
        c->state.ctm = CGAffineTransformConcat(c->state.ctm, t);
}

void CGContextTranslateCTM(CGContextRef c, CGFloat tx, CGFloat ty)
{
    CGContextConcatCTM(c, CGAffineTransformMakeTranslation(tx, ty));
}

void CGContextScaleCTM(CGContextRef c, CGFloat sx, CGFloat sy)
{
    CGContextConcatCTM(c, CGAffineTransformMakeScale(sx, sy));
}

void CGContextClipToRect(CGContextRef c, CGRect rect)
{
    if (c == NULL)
        return;
    /* The argument is in user space, the clip is kept in device space. */
    CGRect device;
    CGAffineTransform t = c->state.ctm;
    CGPoint p0 = CGPointApplyAffineTransform(CGRectStandardize(rect).origin, t);
    CGPoint p1 =
        CGPointApplyAffineTransform(CGPointMake(CGRectGetMaxX(rect), CGRectGetMaxY(rect)), t);
    device = CGRectMake(p0.x < p1.x ? p0.x : p1.x, p0.y < p1.y ? p0.y : p1.y, fabs(p1.x - p0.x),
                        fabs(p1.y - p0.y));
    c->state.clip = CGRectIntersection(c->state.clip, device);
}

CGRect CGContextGetClipBoundingBox(CGContextRef c)
{
    return c ? c->state.clip : CGRectMake(0, 0, 0, 0);
}

/* Path construction ---------------------------------------------------- */

void CGContextBeginPath(CGContextRef c)
{
    if (c == NULL)
        return;
    c->count = 0;
    c->subpathCount = 0;
}

void CGContextMoveToPoint(CGContextRef c, CGFloat x, CGFloat y)
{
    if (c == NULL || c->count == CG_MAX_POINTS)
        return;
    if (c->subpathCount > 0 && c->subpathStart[c->subpathCount - 1] == c->count) {
        /* A move to the start of an empty subpath just replaces it. */
        c->subpathStart[c->subpathCount - 1] = c->count;
    }
    else if (c->subpathCount < CG_MAX_SUBPATHS) {
        c->subpathStart[c->subpathCount++] = c->count;
    }
    c->points[c->count].x = x;
    c->points[c->count].y = y;
    c->count++;
}

void CGContextAddLineToPoint(CGContextRef c, CGFloat x, CGFloat y)
{
    if (c == NULL || c->count == CG_MAX_POINTS || c->subpathCount == 0)
        return;
    c->points[c->count].x = x;
    c->points[c->count].y = y;
    c->count++;
}

void CGContextAddRect(CGContextRef c, CGRect rect)
{
    CGRect r = CGRectStandardize(rect);
    if (CGRectIsEmpty(r))
        return;
    CGContextMoveToPoint(c, r.origin.x, r.origin.y);
    CGContextAddLineToPoint(c, CGRectGetMaxX(r), r.origin.y);
    CGContextAddLineToPoint(c, CGRectGetMaxX(r), CGRectGetMaxY(r));
    CGContextAddLineToPoint(c, r.origin.x, CGRectGetMaxY(r));
    CGContextAddLineToPoint(c, r.origin.x, r.origin.y);
}

void CGContextAddEllipseInRect(CGContextRef c, CGRect rect)
{
    CGRect r = CGRectStandardize(rect);
    if (CGRectIsEmpty(r))
        return;
    const int segments = 48;
    CGFloat cx = CGRectGetMidX(r), cy = CGRectGetMidY(r);
    CGFloat rx = r.size.width / 2, ry = r.size.height / 2;
    for (int i = 0; i < segments; i++) {
        CGFloat a = 2 * 3.14159265358979323846 * (CGFloat)i / segments;
        CGFloat x = cx + rx * cos(a);
        CGFloat y = cy + ry * sin(a);
        if (i == 0)
            CGContextMoveToPoint(c, x, y);
        else
            CGContextAddLineToPoint(c, x, y);
    }
    CGContextClosePath(c);
}

void CGContextClosePath(CGContextRef c)
{
    if (c == NULL || c->subpathCount == 0)
        return;
    size_t start = c->subpathStart[c->subpathCount - 1];
    if (c->count - start < 2)
        return;
    CGPoint first = c->points[start];
    CGPoint last = c->points[c->count - 1];
    if (CGPointEqualToPoint(first, last))
        return;
    CGContextAddLineToPoint(c, first.x, first.y);
}

/* Rasteriser ----------------------------------------------------------- */

static void blend_pixel(CGContextRef c, long x, long y, const CGFloat rgba[4])
{
    if (x < 0 || y < 0)
        return;
    if ((size_t)x >= CGImageGetWidth(c->image) || (size_t)y >= CGImageGetHeight(c->image))
        return;
    if (!CGRectContainsPoint(c->state.clip, CGPointMake(x + 0.5, y + 0.5)))
        return;

    CGFloat sa = rgba[3];
    if (sa <= 0)
        return;
    uint8_t *p =
        CGImageGetData(c->image) + (size_t)y * CGImageGetBytesPerRow(c->image) + (size_t)x * 4;
    CGFloat da = p[3] / 255.0;
    CGFloat out_a = sa + da * (1 - sa);
    if (out_a <= 0) {
        p[0] = p[1] = p[2] = p[3] = 0;
        return;
    }
    for (int i = 0; i < 3; i++) {
        CGFloat src = rgba[i];
        CGFloat dst = p[i] / 255.0;
        CGFloat out = (src * sa + dst * da * (1 - sa)) / out_a;
        p[i] = (uint8_t)(out * 255 + 0.5);
    }
    p[3] = (uint8_t)(out_a * 255 + 0.5);
}

static void fill_polygon(CGContextRef c, const CGPoint *pts, size_t n, CGColorRef color)
{
    if (n < 3 || color == NULL)
        return;
    CGFloat rgba[4];
    CGColorGetComponents(color, rgba);

    /* The rasteriser works in device space: apply the CTM once here so fills
     * and strokes honour it exactly as CGContextFillRect does. */
    CGPoint *device = malloc(sizeof(CGPoint) * n);
    if (device == NULL)
        return;
    for (size_t i = 0; i < n; i++)
        device[i] = CGPointApplyAffineTransform(pts[i], c->state.ctm);

    CGFloat miny = device[0].y, maxy = device[0].y;
    for (size_t i = 1; i < n; i++) {
        if (device[i].y < miny)
            miny = device[i].y;
        if (device[i].y > maxy)
            maxy = device[i].y;
    }
    long y0 = (long)floor(miny - 0.5) + 1;
    long y1 = (long)ceil(maxy - 0.5);
    CGFloat *spans = malloc(sizeof(CGFloat) * 2 * n);
    if (spans == NULL) {
        free(device);
        return;
    }

    for (long y = y0; y < y1; y++) {
        CGFloat yc = (CGFloat)y + 0.5;
        size_t found = 0;
        for (size_t i = 0; i < n; i++) {
            CGPoint a = device[i];
            CGPoint b = device[(i + 1) % n];
            if (a.y == b.y)
                continue;
            if ((yc >= a.y && yc < b.y) || (yc >= b.y && yc < a.y)) {
                CGFloat t = (yc - a.y) / (b.y - a.y);
                spans[found++] = a.x + (b.x - a.x) * t;
            }
        }
        /* insertion sort: at most a few crossings per scanline */
        for (size_t i = 1; i < found; i++) {
            CGFloat v = spans[i];
            size_t j = i;
            while (j > 0 && spans[j - 1] > v) {
                spans[j] = spans[j - 1];
                j--;
            }
            spans[j] = v;
        }
        for (size_t i = 0; i + 1 < found; i += 2) {
            long xs = (long)ceil(spans[i] - 0.5);
            long xe = (long)ceil(spans[i + 1] - 0.5) - 1;
            for (long x = xs; x <= xe; x++)
                blend_pixel(c, x, y, rgba);
        }
    }
    free(spans);
    free(device);
}

static size_t subpath_end(CGContextRef c, size_t index)
{
    if (index + 1 < c->subpathCount)
        return c->subpathStart[index + 1];
    return c->count;
}

void CGContextFillPath(CGContextRef c)
{
    if (c == NULL)
        return;
    CGColorRef color = color_or(c->state.fill, true);
    for (size_t i = 0; i < c->subpathCount; i++) {
        size_t start = c->subpathStart[i];
        size_t end = subpath_end(c, i);
        if (end - start >= 3)
            fill_polygon(c, c->points + start, end - start, color);
    }
}

static void fill_quad(CGContextRef c, CGPoint p0, CGPoint p1, CGPoint p2, CGPoint p3,
                      CGColorRef color)
{
    CGPoint quad[4] = {p0, p1, p2, p3};
    fill_polygon(c, quad, 4, color);
}

void CGContextStrokePath(CGContextRef c)
{
    if (c == NULL)
        return;
    CGColorRef color = color_or(c->state.stroke, false);
    CGFloat scale = sqrt(fabs(c->state.ctm.a * c->state.ctm.d - c->state.ctm.b * c->state.ctm.c));
    if (scale <= 0)
        scale = 1;
    CGFloat half = c->state.lineWidth * scale / 2;
    if (half <= 0)
        return;

    for (size_t s = 0; s < c->subpathCount; s++) {
        size_t start = c->subpathStart[s];
        size_t end = subpath_end(c, s);
        if (end - start < 2)
            continue;
        for (size_t i = start; i + 1 < end; i++) {
            CGPoint a = c->points[i];
            CGPoint b = c->points[i + 1];
            CGFloat dx = b.x - a.x, dy = b.y - a.y;
            CGFloat len = sqrt(dx * dx + dy * dy);
            if (len <= 0)
                continue;
            CGFloat nx = -dy / len * half, ny = dx / len * half;
            fill_quad(c, CGPointMake(a.x + nx, a.y + ny), CGPointMake(b.x + nx, b.y + ny),
                      CGPointMake(b.x - nx, b.y - ny), CGPointMake(a.x - nx, a.y - ny), color);
        }
        /* caps at the ends of the subpath */
        CGPoint p = c->points[start];
        CGPoint q = c->points[start + 1];
        CGFloat dx = q.x - p.x, dy = q.y - p.y;
        CGFloat len = sqrt(dx * dx + dy * dy);
        if (len > 0) {
            CGFloat nx = -dy / len * half, ny = dx / len * half;
            fill_quad(c, CGPointMake(p.x + nx, p.y + ny),
                      CGPointMake(p.x + (dx / len) * half + nx, p.y + (dy / len) * half + ny),
                      CGPointMake(p.x + (dx / len) * half - nx, p.y + (dy / len) * half - ny),
                      CGPointMake(p.x - nx, p.y - ny), color);
        }
        p = c->points[end - 1];
        q = c->points[end - 2];
        dx = p.x - q.x;
        dy = p.y - q.y;
        len = sqrt(dx * dx + dy * dy);
        if (len > 0) {
            CGFloat nx = -dy / len * half, ny = dx / len * half;
            fill_quad(c, CGPointMake(p.x + nx, p.y + ny),
                      CGPointMake(p.x + (dx / len) * half + nx, p.y + (dy / len) * half + ny),
                      CGPointMake(p.x + (dx / len) * half - nx, p.y + (dy / len) * half - ny),
                      CGPointMake(p.x - nx, p.y - ny), color);
        }
    }
}

void CGContextFillRect(CGContextRef c, CGRect rect)
{
    if (c == NULL)
        return;
    CGRect r = CGRectStandardize(rect);
    if (CGRectIsEmpty(r))
        return;
    CGPoint quad[4];
    quad[0] = CGPointMake(r.origin.x, r.origin.y);
    quad[1] = CGPointMake(CGRectGetMaxX(r), r.origin.y);
    quad[2] = CGPointMake(CGRectGetMaxX(r), CGRectGetMaxY(r));
    quad[3] = CGPointMake(r.origin.x, CGRectGetMaxY(r));
    fill_polygon(c, quad, 4, color_or(c->state.fill, true));
}

void CGContextStrokeRect(CGContextRef c, CGRect rect)
{
    CGRect r = CGRectStandardize(rect);
    if (CGRectIsEmpty(r))
        return;
    CGFloat w = c->state.lineWidth;
    CGContextFillRect(c, CGRectMake(r.origin.x, r.origin.y, r.size.width, w));
    CGContextFillRect(c, CGRectMake(r.origin.x, CGRectGetMaxY(r) - w, r.size.width, w));
    CGContextFillRect(c, CGRectMake(r.origin.x, r.origin.y, w, r.size.height));
    CGContextFillRect(c, CGRectMake(CGRectGetMaxX(r) - w, r.origin.y, w, r.size.height));
}

void CGContextClearRect(CGContextRef c, CGRect rect)
{
    if (c == NULL)
        return;
    CGColorRef saved = c->state.fill;
    c->state.fill = CGColorCreateRGBA(0, 0, 0, 0);
    CGContextFillRect(c, rect);
    c->state.fill = saved;
}
