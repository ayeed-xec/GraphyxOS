// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The drawing context: graphics states, the current path, painting and clipping. Claims 55 to 71
// of Docs/spec/CoreGraphics.md.

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"

// ---- the object ----

static void dash_release(struct dash *dash)
{
    if (dash != NULL && atomic_fetch_sub_explicit(&dash->references, 1, memory_order_acq_rel) == 1)
        free(dash);
}

static void state_clear(struct state *state)
{
    clip_release(state->clip);
    CGColorSpaceRelease(state->fill.space);
    CGColorSpaceRelease(state->stroke.space);
    dash_release(state->dash);
}

static void context_finalize(CFTypeRef cf)
{
    struct CGContext *context = (struct CGContext *)cf;
    struct state *state;

    while ((state = context->state) != NULL) {
        context->state = state->next;
        state_clear(state);
        free(state);
    }
    while ((state = context->free_states) != NULL) {
        context->free_states = state->next;
        free(state);
    }
    path_destroy(&context->path);
    raster_destroy(context->raster);
    if (context->ops != NULL)
        context->ops->destroy(context);
}

static const CFRuntimeClass context_class = {
    .className = "CGContext",
    .finalize = context_finalize,
};

static CFTypeID context_type;
static pthread_once_t context_once = PTHREAD_ONCE_INIT;

static void context_register(void)
{
    context_type = _CFRuntimeRegisterClass(&context_class);
}

CFTypeID CGContextGetTypeID(void)
{
    pthread_once(&context_once, context_register);
    return context_type;
}

CGContextRef CGContextRetain(CGContextRef c)
{
    if (c != NULL)
        CFRetain(c);
    return c;
}

void CGContextRelease(CGContextRef c)
{
    if (c != NULL)
        CFRelease(c);
}

static struct paint paint_black(void)
{
    return (struct paint){CGColorSpaceRetain(color_space_shared(COLOR_DEVICE_GRAY)), {0, 1}};
}

CGContextRef context_create(const struct context_ops *ops, void *kind, int32_t width,
                            int32_t height)
{
    CGContextRef context = object_create(CGContextGetTypeID(), sizeof(*context));
    struct state *state = calloc(1, sizeof(*state));

    if (context == NULL) {
        struct CGContext none = {.ops = ops, .kind = kind};

        free(state);
        ops->destroy(&none);
        return NULL;
    }
    context->ops = ops;
    context->kind = kind;
    context->bounds = (struct pixel_box){0, 0, width, height};
    context->allows_antialiasing = true;
    context->raster = raster_create();
    context->state = state;
    path_init(&context->path);
    if (state != NULL) {
        state->ctm = affine_identity;
        state->clip = clip_create(context->bounds);
        state->fill = paint_black();
        state->stroke = paint_black();
        state->line_width = 1;
        state->miter_limit = 10;
        state->alpha = 1;
        state->cap = kCGLineCapButt;
        state->join = kCGLineJoinMiter;
        state->blend_mode = kCGBlendModeNormal;
        state->interpolation = kCGInterpolationDefault;
        state->intent = kCGRenderingIntentDefault;
        state->should_antialias = true;
    }
    if (state == NULL || state->clip == NULL || state->fill.space == NULL ||
        state->stroke.space == NULL || context->raster == NULL) {
        CFRelease(context);
        return NULL;
    }
    return context;
}

// False, with a report, for a NULL context.
#define HAS_CONTEXT(c) ((c) != NULL || missing_context(__func__))

static bool missing_context(const char *function)
{
    static atomic_flag reported = ATOMIC_FLAG_INIT;

    report_misuse(&reported, function, "the context is NULL");
    return false;
}

// ---- graphics states ----

void CGContextSaveGState(CGContextRef c)
{
    struct state *state;

    if (!HAS_CONTEXT(c))
        return;
    state = c->free_states;
    if (state != NULL)
        c->free_states = state->next;
    else
        state = malloc(sizeof(*state));
    if (state == NULL) {
        // The restore that belongs to this save would take away another state.
        REPORT_MISUSE("no memory for a graphics state");
        abort();
    }
    *state = *c->state;
    state->next = c->state;
    clip_retain(state->clip);
    CGColorSpaceRetain(state->fill.space);
    CGColorSpaceRetain(state->stroke.space);
    if (state->dash != NULL)
        atomic_fetch_add_explicit(&state->dash->references, 1, memory_order_relaxed);
    c->state = state;
}

void CGContextRestoreGState(CGContextRef c)
{
    struct state *state;

    if (!HAS_CONTEXT(c))
        return;
    state = c->state;
    if (state->next == NULL) {
        REPORT_MISUSE("no graphics state was saved");
        return;
    }
    c->state = state->next;
    state_clear(state);
    state->next = c->free_states;
    c->free_states = state;
}

// ---- the transform ----

// Each new operation is applied to a point before the ones already there (claim 28).
static void ctm_prepend(CGContextRef c, struct affine m)
{
    c->state->ctm = affine_concat(&m, &c->state->ctm);
}

void CGContextScaleCTM(CGContextRef c, CGFloat sx, CGFloat sy)
{
    if (HAS_CONTEXT(c))
        ctm_prepend(c, (struct affine){sx, 0, 0, sy, 0, 0});
}

void CGContextTranslateCTM(CGContextRef c, CGFloat tx, CGFloat ty)
{
    if (HAS_CONTEXT(c))
        ctm_prepend(c, (struct affine){1, 0, 0, 1, tx, ty});
}

void CGContextRotateCTM(CGContextRef c, CGFloat angle)
{
    if (HAS_CONTEXT(c))
        ctm_prepend(c, affine_from(CGAffineTransformMakeRotation(angle)));
}

void CGContextConcatCTM(CGContextRef c, CGAffineTransform transform)
{
    if (HAS_CONTEXT(c))
        ctm_prepend(c, affine_from(transform));
}

CGAffineTransform CGContextGetCTM(CGContextRef c)
{
    return HAS_CONTEXT(c) ? transform_from(c->state->ctm) : CGAffineTransformIdentity;
}

CGAffineTransform CGContextGetUserSpaceToDeviceSpaceTransform(CGContextRef c)
{
    return CGContextGetCTM(c);
}

static CGAffineTransform device_to_user(CGContextRef c)
{
    return CGAffineTransformInvert(CGContextGetCTM(c));
}

CGPoint CGContextConvertPointToDeviceSpace(CGContextRef c, CGPoint point)
{
    return CGPointApplyAffineTransform(point, CGContextGetCTM(c));
}

CGPoint CGContextConvertPointToUserSpace(CGContextRef c, CGPoint point)
{
    return CGPointApplyAffineTransform(point, device_to_user(c));
}

CGSize CGContextConvertSizeToDeviceSpace(CGContextRef c, CGSize size)
{
    return CGSizeApplyAffineTransform(size, CGContextGetCTM(c));
}

CGSize CGContextConvertSizeToUserSpace(CGContextRef c, CGSize size)
{
    return CGSizeApplyAffineTransform(size, device_to_user(c));
}

CGRect CGContextConvertRectToDeviceSpace(CGContextRef c, CGRect rect)
{
    return CGRectApplyAffineTransform(rect, CGContextGetCTM(c));
}

CGRect CGContextConvertRectToUserSpace(CGContextRef c, CGRect rect)
{
    return CGRectApplyAffineTransform(rect, device_to_user(c));
}

// ---- parameters ----

void CGContextSetLineWidth(CGContextRef c, CGFloat width)
{
    if (HAS_CONTEXT(c))
        c->state->line_width = width;
}

void CGContextSetLineCap(CGContextRef c, CGLineCap cap)
{
    if (HAS_CONTEXT(c))
        c->state->cap = cap;
}

void CGContextSetLineJoin(CGContextRef c, CGLineJoin join)
{
    if (HAS_CONTEXT(c))
        c->state->join = join;
}

void CGContextSetMiterLimit(CGContextRef c, CGFloat limit)
{
    if (HAS_CONTEXT(c))
        c->state->miter_limit = limit;
}

void CGContextSetLineDash(CGContextRef c, CGFloat phase, const CGFloat *lengths, size_t count)
{
    struct dash *dash = NULL;

    if (!HAS_CONTEXT(c))
        return;
    if (lengths != NULL && count > 0) {
        if (count <= (SIZE_MAX - sizeof(*dash)) / sizeof(double))
            dash = malloc(sizeof(*dash) + count * sizeof(double));
        if (dash == NULL) {
            REPORT_MISUSE("no memory for the dash lengths");
            return;
        }
        atomic_init(&dash->references, 1);
        dash->count = count;
        memcpy(dash->lengths, lengths, count * sizeof(double));
    }
    dash_release(c->state->dash);
    c->state->dash = dash;
    c->state->dash_phase = phase;
}

void CGContextSetFlatness(CGContextRef c, CGFloat flatness)
{
    if (HAS_CONTEXT(c))
        c->state->flatness = flatness;
}

// Limited to 0 to 1. Ours: pending-probe coregraphics/gstate:alpha.
void CGContextSetAlpha(CGContextRef c, CGFloat alpha)
{
    if (HAS_CONTEXT(c))
        c->state->alpha = alpha > 0 ? fmin(alpha, 1) : 0;
}

void CGContextSetBlendMode(CGContextRef c, CGBlendMode mode)
{
    if (!HAS_CONTEXT(c))
        return;
    if (mode != kCGBlendModeNormal && mode != kCGBlendModeCopy && mode != kCGBlendModeClear)
        REPORT_MISUSE("this blend mode is not implemented yet; drawing uses the normal one");
    c->state->blend_mode = mode;
}

void CGContextSetRenderingIntent(CGContextRef c, CGColorRenderingIntent intent)
{
    if (HAS_CONTEXT(c))
        c->state->intent = intent;
}

void CGContextSetInterpolationQuality(CGContextRef c, CGInterpolationQuality quality)
{
    if (HAS_CONTEXT(c))
        c->state->interpolation = quality;
}

CGInterpolationQuality CGContextGetInterpolationQuality(CGContextRef c)
{
    return HAS_CONTEXT(c) ? c->state->interpolation : kCGInterpolationDefault;
}

void CGContextSetShouldAntialias(CGContextRef c, bool shouldAntialias)
{
    if (HAS_CONTEXT(c))
        c->state->should_antialias = shouldAntialias;
}

// Not part of the graphics state.
void CGContextSetAllowsAntialiasing(CGContextRef c, bool allowsAntialiasing)
{
    if (HAS_CONTEXT(c))
        c->allows_antialiasing = allowsAntialiasing;
}

// ---- colours ----

// `components` is NULL for the first colour of a space: black, or what is nearest to it.
static void paint_set(struct paint *paint, CGColorSpaceRef space, const CGFloat *components)
{
    size_t count = CGColorSpaceGetNumberOfComponents(space);

    if (space == NULL) {
        REPORT_MISUSE("the color space is NULL");
        return;
    }
    if (space != paint->space) {
        CGColorSpaceRelease(paint->space);
        paint->space = CGColorSpaceRetain(space);
    }
    memset(paint->components, 0, sizeof(paint->components));
    if (components != NULL) {
        memcpy(paint->components, components, (count + 1) * sizeof(CGFloat));
    }
    else {
        paint->components[count] = 1;
        if (CGColorSpaceGetModel(space) == kCGColorSpaceModelCMYK)
            paint->components[3] = 1;
    }
}

void CGContextSetFillColorWithColor(CGContextRef c, CGColorRef color)
{
    if (HAS_CONTEXT(c) && color != NULL)
        paint_set(&c->state->fill, color->space, color->components);
}

void CGContextSetStrokeColorWithColor(CGContextRef c, CGColorRef color)
{
    if (HAS_CONTEXT(c) && color != NULL)
        paint_set(&c->state->stroke, color->space, color->components);
}

void CGContextSetFillColorSpace(CGContextRef c, CGColorSpaceRef space)
{
    if (HAS_CONTEXT(c))
        paint_set(&c->state->fill, space, NULL);
}

void CGContextSetStrokeColorSpace(CGContextRef c, CGColorSpaceRef space)
{
    if (HAS_CONTEXT(c))
        paint_set(&c->state->stroke, space, NULL);
}

void CGContextSetFillColor(CGContextRef c, const CGFloat *components)
{
    if (HAS_CONTEXT(c) && components != NULL)
        paint_set(&c->state->fill, c->state->fill.space, components);
}

void CGContextSetStrokeColor(CGContextRef c, const CGFloat *components)
{
    if (HAS_CONTEXT(c) && components != NULL)
        paint_set(&c->state->stroke, c->state->stroke.space, components);
}

void CGContextSetGrayFillColor(CGContextRef c, CGFloat gray, CGFloat alpha)
{
    if (HAS_CONTEXT(c))
        paint_set(&c->state->fill, color_space_shared(COLOR_DEVICE_GRAY), (CGFloat[]){gray, alpha});
}

void CGContextSetGrayStrokeColor(CGContextRef c, CGFloat gray, CGFloat alpha)
{
    if (HAS_CONTEXT(c))
        paint_set(&c->state->stroke, color_space_shared(COLOR_DEVICE_GRAY),
                  (CGFloat[]){gray, alpha});
}

void CGContextSetRGBFillColor(CGContextRef c, CGFloat red, CGFloat green, CGFloat blue,
                              CGFloat alpha)
{
    if (HAS_CONTEXT(c))
        paint_set(&c->state->fill, color_space_shared(COLOR_DEVICE_RGB),
                  (CGFloat[]){red, green, blue, alpha});
}

void CGContextSetRGBStrokeColor(CGContextRef c, CGFloat red, CGFloat green, CGFloat blue,
                                CGFloat alpha)
{
    if (HAS_CONTEXT(c))
        paint_set(&c->state->stroke, color_space_shared(COLOR_DEVICE_RGB),
                  (CGFloat[]){red, green, blue, alpha});
}

// ---- the current path ----

void CGContextBeginPath(CGContextRef c)
{
    if (HAS_CONTEXT(c))
        path_reset(&c->path);
}

void CGContextMoveToPoint(CGContextRef c, CGFloat x, CGFloat y)
{
    if (HAS_CONTEXT(c))
        (void)path_move(&c->path, &c->state->ctm, x, y);
}

static bool has_point(CGContextRef c)
{
    if (c->path.has_current)
        return true;
    REPORT_MISUSE("the path has no current point");
    return false;
}

void CGContextAddLineToPoint(CGContextRef c, CGFloat x, CGFloat y)
{
    if (HAS_CONTEXT(c) && has_point(c))
        (void)path_line(&c->path, &c->state->ctm, x, y);
}

void CGContextAddCurveToPoint(CGContextRef c, CGFloat cp1x, CGFloat cp1y, CGFloat cp2x,
                              CGFloat cp2y, CGFloat x, CGFloat y)
{
    if (HAS_CONTEXT(c) && has_point(c))
        (void)path_cubic(&c->path, &c->state->ctm, cp1x, cp1y, cp2x, cp2y, x, y);
}

void CGContextAddQuadCurveToPoint(CGContextRef c, CGFloat cpx, CGFloat cpy, CGFloat x, CGFloat y)
{
    if (HAS_CONTEXT(c) && has_point(c))
        (void)path_quad(&c->path, &c->state->ctm, cpx, cpy, x, y);
}

void CGContextClosePath(CGContextRef c)
{
    if (HAS_CONTEXT(c))
        (void)path_close(&c->path);
}

static void add_rect(struct path *path, const struct affine *m, CGRect rect)
{
    if (!CGRectIsNull(rect))
        (void)path_rect(path, m, rect.origin.x, rect.origin.y, rect.size.width, rect.size.height);
}

void CGContextAddRect(CGContextRef c, CGRect rect)
{
    if (HAS_CONTEXT(c))
        add_rect(&c->path, &c->state->ctm, rect);
}

void CGContextAddRects(CGContextRef c, const CGRect *rects, size_t count)
{
    for (size_t i = 0; HAS_CONTEXT(c) && rects != NULL && i < count; i++)
        add_rect(&c->path, &c->state->ctm, rects[i]);
}

void CGContextAddLines(CGContextRef c, const CGPoint *points, size_t count)
{
    if (!HAS_CONTEXT(c) || points == NULL || count == 0)
        return;
    (void)path_move(&c->path, &c->state->ctm, points[0].x, points[0].y);
    for (size_t i = 1; i < count; i++)
        (void)path_line(&c->path, &c->state->ctm, points[i].x, points[i].y);
}

void CGContextAddEllipseInRect(CGContextRef c, CGRect rect)
{
    if (HAS_CONTEXT(c) && !CGRectIsNull(rect))
        (void)path_ellipse(&c->path, &c->state->ctm, rect.origin.x, rect.origin.y, rect.size.width,
                           rect.size.height);
}

void CGContextAddArc(CGContextRef c, CGFloat x, CGFloat y, CGFloat radius, CGFloat startAngle,
                     CGFloat endAngle, int clockwise)
{
    if (HAS_CONTEXT(c))
        (void)path_arc(&c->path, &c->state->ctm, x, y, radius, startAngle, endAngle,
                       clockwise != 0);
}

// The current point, which is kept in device space, goes to user space for the tangent points, so
// the arc is made there. Nothing can be made when the matrix has no inverse.
void CGContextAddArcToPoint(CGContextRef c, CGFloat x1, CGFloat y1, CGFloat x2, CGFloat y2,
                            CGFloat radius)
{
    if (HAS_CONTEXT(c) && has_point(c))
        (void)path_arc_to(&c->path, &c->state->ctm, x1, y1, x2, y2, radius);
}

void CGContextAddPath(CGContextRef c, CGPathRef path)
{
    if (HAS_CONTEXT(c) && path != NULL)
        (void)path_append(&c->path, &c->state->ctm, &path->path);
}

bool CGContextIsPathEmpty(CGContextRef c)
{
    return !HAS_CONTEXT(c) || c->path.element_count == 0;
}

CGPoint CGContextGetPathCurrentPoint(CGContextRef c)
{
    if (!HAS_CONTEXT(c) || !c->path.has_current)
        return CGPointZero;
    return CGContextConvertPointToUserSpace(c, CGPointMake(c->path.current.x, c->path.current.y));
}

// The current path in user space. False without memory, or when the matrix has no inverse.
static bool path_in_user_space(CGContextRef c, struct path *path)
{
    struct affine inverse;

    path_init(path);
    if (affine_invert(c->state->ctm, &inverse) && path_copy(path, &c->path, &inverse))
        return true;
    path_destroy(path);
    return false;
}

CGRect CGContextGetPathBoundingBox(CGContextRef c)
{
    CGRect rect = CGRectNull;
    struct path path;
    struct box box;

    if (!HAS_CONTEXT(c) || !path_in_user_space(c, &path))
        return CGRectNull;
    if (path_control_box(&path, &box))
        rect = rect_from(box);
    path_destroy(&path);
    return rect;
}

CGPathRef CGContextCopyPath(CGContextRef c)
{
    struct path path;

    if (!HAS_CONTEXT(c) || c->path.element_count == 0 || !path_in_user_space(c, &path))
        return NULL;
    return path_object_create(&path, false);
}

// ---- painting ----

static double tolerance(const struct state *state)
{
    return state->flatness > 0 ? fmin(state->flatness, DRAW_TOLERANCE) : DRAW_TOLERANCE;
}

// From device space to rows, which count from the top.
static struct affine to_rows(CGContextRef c)
{
    return (struct affine){1, 0, 0, -1, 0, c->bounds.y1};
}

// Gives the raster the shape of a path that is mapped to device space by `m`, NULL if it is there
// already. False when nothing can be painted.
static bool raster_fill(CGContextRef c, const struct path *path, const struct affine *m)
{
    struct affine rows = to_rows(c);
    struct path_sink sink = raster_sink(c->raster);

    if (m != NULL)
        rows = affine_concat(m, &rows);
    return raster_begin(c->raster, clip_box(c->state->clip), context_antialiases(c)) &&
           path_flatten(path, &rows, tolerance(c->state), &sink);
}

// Sends the stroke of the current path, mapped by `to` after the matrix, to `sink`.
static bool stroke_current(CGContextRef c, const struct affine *to, double width,
                           const struct path_sink *sink)
{
    const struct state *state = c->state;
    struct stroke_style style = {
        .width = width,
        .cap = stroke_cap_from(state->cap),
        .join = stroke_join_from(state->join),
        .miter_limit = state->miter_limit,
        .dash = state->dash != NULL ? state->dash->lengths : NULL,
        .dash_count = state->dash != NULL ? state->dash->count : 0,
        .dash_phase = state->dash_phase,
    };
    struct affine m = to != NULL ? affine_concat(&state->ctm, to) : state->ctm;
    struct path path;
    bool sent;

    if (!path_in_user_space(c, &path))
        return false;
    sent = path_stroke(&path, &style, &m, tolerance(state), sink);
    path_destroy(&path);
    return sent;
}

static void paint_fill(CGContextRef c, const struct path *path, const struct affine *m,
                       enum fill_rule rule)
{
    if (raster_fill(c, path, m))
        c->ops->paint_raster(c, rule, &c->state->fill);
}

static void paint_stroke(CGContextRef c, double width)
{
    struct affine rows = to_rows(c);
    struct path_sink sink = raster_sink(c->raster);

    if (raster_begin(c->raster, clip_box(c->state->clip), context_antialiases(c)) &&
        stroke_current(c, &rows, width, &sink))
        c->ops->paint_raster(c, FILL_WINDING, &c->state->stroke);
}

void CGContextDrawPath(CGContextRef c, CGPathDrawingMode mode)
{
    if (!HAS_CONTEXT(c))
        return;
    if (mode == kCGPathFill || mode == kCGPathFillStroke)
        paint_fill(c, &c->path, NULL, FILL_WINDING);
    else if (mode == kCGPathEOFill || mode == kCGPathEOFillStroke)
        paint_fill(c, &c->path, NULL, FILL_EVEN_ODD);
    if (mode == kCGPathStroke || mode == kCGPathFillStroke || mode == kCGPathEOFillStroke)
        paint_stroke(c, c->state->line_width);
    path_reset(&c->path);
}

void CGContextFillPath(CGContextRef c)
{
    CGContextDrawPath(c, kCGPathFill);
}

void CGContextEOFillPath(CGContextRef c)
{
    CGContextDrawPath(c, kCGPathEOFill);
}

void CGContextStrokePath(CGContextRef c)
{
    CGContextDrawPath(c, kCGPathStroke);
}

void CGContextReplacePathWithStrokedPath(CGContextRef c)
{
    struct path outline;
    struct path_sink sink;

    if (!HAS_CONTEXT(c))
        return;
    path_init(&outline);
    sink = path_sink_to(&outline);
    if (stroke_current(c, NULL, c->state->line_width, &sink)) {
        struct path old = c->path;

        c->path = outline;
        outline = old;
    }
    path_destroy(&outline);
}

// True when a point of user space would be painted.
bool CGContextPathContainsPoint(CGContextRef c, CGPoint point, CGPathDrawingMode mode)
{
    struct point device;
    struct path outline;
    struct path_sink sink;
    bool inside = false;
    int winding;

    if (!HAS_CONTEXT(c))
        return false;
    point = CGContextConvertPointToDeviceSpace(c, point);
    device = (struct point){point.x, point.y};
    winding = path_winding(&c->path, NULL, device);
    if (mode == kCGPathFill || mode == kCGPathFillStroke)
        inside = winding != 0;
    else if (mode == kCGPathEOFill || mode == kCGPathEOFillStroke)
        inside = (winding & 1) != 0;
    if (inside || mode == kCGPathFill || mode == kCGPathEOFill)
        return inside;
    path_init(&outline);
    sink = path_sink_to(&outline);
    if (stroke_current(c, NULL, c->state->line_width, &sink))
        inside = path_winding(&outline, NULL, device) != 0;
    path_destroy(&outline);
    return inside;
}

// ---- rectangles ----

// The box in rows and columns of a rectangle of user space. False when it is not a box there.
// The infinite rectangle is the whole context, whatever the matrix.
static bool rect_to_box(CGContextRef c, CGRect rect, struct box *box)
{
    const struct affine *m = &c->state->ctm;
    struct affine rows;
    struct point a, b;

    if (CGRectIsInfinite(rect)) {
        *box = (struct box){c->bounds.x0, c->bounds.y0, c->bounds.x1, c->bounds.y1};
        return true;
    }
    if (!(m->b == 0 && m->c == 0) && !(m->a == 0 && m->d == 0))
        return false;
    rows = to_rows(c);
    rows = affine_concat(m, &rows);
    a = affine_apply(&rows, (struct point){rect.origin.x, rect.origin.y});
    b = affine_apply(
        &rows, (struct point){rect.origin.x + rect.size.width, rect.origin.y + rect.size.height});
    *box = (struct box){fmin(a.x, b.x), fmin(a.y, b.y), fmax(a.x, b.x), fmax(a.y, b.y)};
    return true;
}

// Each of these clears the current path, as documented.

void CGContextFillRects(CGContextRef c, const CGRect *rects, size_t count)
{
    struct box box;

    if (!HAS_CONTEXT(c))
        return;
    path_reset(&c->path);
    if (rects == NULL || count == 0)
        return;
    if (count == 1 && !CGRectIsNull(rects[0]) && rect_to_box(c, rects[0], &box)) {
        c->ops->paint_box(c, box, &c->state->fill, false);
        return;
    }
    // One shape: where two of the rectangles overlap the colour is painted once. Ours:
    // pending-probe coregraphics/fill:rects.
    for (size_t i = 0; i < count; i++) {
        if (CGRectIsInfinite(rects[i])) {
            path_reset(&c->path);
            CGContextFillRects(c, &rects[i], 1);
            return;
        }
        add_rect(&c->path, &c->state->ctm, rects[i]);
    }
    paint_fill(c, &c->path, NULL, FILL_WINDING);
    path_reset(&c->path);
}

void CGContextFillRect(CGContextRef c, CGRect rect)
{
    CGContextFillRects(c, &rect, 1);
}

void CGContextStrokeRectWithWidth(CGContextRef c, CGRect rect, CGFloat width)
{
    if (!HAS_CONTEXT(c))
        return;
    path_reset(&c->path);
    add_rect(&c->path, &c->state->ctm, rect);
    paint_stroke(c, width);
    path_reset(&c->path);
}

void CGContextStrokeRect(CGContextRef c, CGRect rect)
{
    if (HAS_CONTEXT(c))
        CGContextStrokeRectWithWidth(c, rect, c->state->line_width);
}

// Not painting: the colour, the alpha and the blend mode have no part in it, the clip has (claim
// 63).
void CGContextClearRect(CGContextRef c, CGRect rect)
{
    struct path path;
    struct box box;

    if (!HAS_CONTEXT(c) || CGRectIsNull(rect))
        return;
    if (rect_to_box(c, rect, &box)) {
        c->ops->paint_box(c, box, NULL, true);
        return;
    }
    path_init(&path);
    add_rect(&path, &c->state->ctm, rect);
    if (raster_fill(c, &path, NULL))
        c->ops->clear_raster(c);
    path_destroy(&path);
}

void CGContextFillEllipseInRect(CGContextRef c, CGRect rect)
{
    CGContextBeginPath(c);
    CGContextAddEllipseInRect(c, rect);
    CGContextFillPath(c);
}

void CGContextStrokeEllipseInRect(CGContextRef c, CGRect rect)
{
    CGContextBeginPath(c);
    CGContextAddEllipseInRect(c, rect);
    CGContextStrokePath(c);
}

// Each pair of points is a line of its own.
void CGContextStrokeLineSegments(CGContextRef c, const CGPoint *points, size_t count)
{
    CGContextBeginPath(c);
    for (size_t i = 0; points != NULL && i + 1 < count; i += 2) {
        CGContextMoveToPoint(c, points[i].x, points[i].y);
        CGContextAddLineToPoint(c, points[i + 1].x, points[i + 1].y);
    }
    CGContextStrokePath(c);
}

// ---- clipping ----

// Takes `clip`, which is NULL when there was no memory for it. Drawing without the clip that was
// asked for could show what should be hidden, so then nothing more is drawn in this state.
static void clip_set(CGContextRef c, struct clip *clip)
{
    if (clip == NULL) {
        REPORT_MISUSE("no memory for the clip");
        clip = clip_create((struct pixel_box){0, 0, 0, 0});
        if (clip == NULL)
            abort();
    }
    clip_release(c->state->clip);
    c->state->clip = clip;
}

static void clip_to_path(CGContextRef c, enum fill_rule rule)
{
    bool has_shape = raster_fill(c, &c->path, NULL);

    clip_set(c, has_shape ? clip_intersect_raster(c->state->clip, c->raster, rule) : NULL);
    path_reset(&c->path);
}

void CGContextClip(CGContextRef c)
{
    if (HAS_CONTEXT(c))
        clip_to_path(c, FILL_WINDING);
}

void CGContextEOClip(CGContextRef c)
{
    if (HAS_CONTEXT(c))
        clip_to_path(c, FILL_EVEN_ODD);
}

void CGContextClipToRects(CGContextRef c, const CGRect *rects, size_t count)
{
    struct box few[16], *boxes = few;
    size_t used = 0;
    bool all_boxes = true;

    if (!HAS_CONTEXT(c))
        return;
    path_reset(&c->path);
    if (rects == NULL)
        count = 0;
    if (count > sizeof(few) / sizeof(few[0]))
        boxes = calloc(count, sizeof(*boxes));
    if (boxes == NULL) {
        clip_set(c, NULL);
        return;
    }
    for (size_t i = 0; i < count && all_boxes; i++)
        if (!CGRectIsNull(rects[i]))
            all_boxes = rect_to_box(c, rects[i], &boxes[used++]);
    if (all_boxes) {
        clip_set(c,
                 used == 1
                     ? clip_intersect_rect(c->state->clip, boxes[0], context_antialiases(c))
                     : clip_intersect_rects(c->state->clip, boxes, used, context_antialiases(c)));
    }
    else {
        bool everything = false;

        for (size_t i = 0; i < count; i++) {
            everything = everything || CGRectIsInfinite(rects[i]);
            add_rect(&c->path, &c->state->ctm, rects[i]);
        }
        if (!everything)
            clip_to_path(c, FILL_WINDING);
        path_reset(&c->path);
    }
    if (boxes != few)
        free(boxes);
}

void CGContextClipToRect(CGContextRef c, CGRect rect)
{
    CGContextClipToRects(c, &rect, 1);
}

void CGContextResetClip(CGContextRef c)
{
    if (HAS_CONTEXT(c))
        clip_set(c, clip_create(c->bounds));
}

CGRect CGContextGetClipBoundingBox(CGContextRef c)
{
    struct pixel_box box;

    if (!HAS_CONTEXT(c))
        return CGRectNull;
    box = clip_box(c->state->clip);
    if (pixel_box_is_empty(box))
        return CGRectNull;
    return CGContextConvertRectToUserSpace(
        c, CGRectMake(box.x0, c->bounds.y1 - box.y1, box.x1 - box.x0, box.y1 - box.y0));
}

// ---- the rest ----

// A bitmap is always up to date; the kinds that send their drawing somewhere have work to do here
// from phase 11 on.
void CGContextFlush(CGContextRef c)
{
    (void)HAS_CONTEXT(c);
}

void CGContextSynchronize(CGContextRef c)
{
    (void)HAS_CONTEXT(c);
}
