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
    CGPatternRelease(state->fill.pattern);
    CGPatternRelease(state->stroke.pattern);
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
    thin_destroy(context->thin);
    if (context->ops != NULL)
        context->ops->destroy(context);
}

static CFStringRef context_describe(CFTypeRef cf)
{
    CGContextRef context = (CGContextRef)cf;

    return context->ops->describe(context);
}

static const CFRuntimeClass context_class = {
    .className = "CGContext",
    .finalize = context_finalize,
    .copyDebugDesc = context_describe,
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
    return (struct paint){CGColorSpaceRetain(color_space_shared(COLOR_DEVICE_GRAY)), NULL, {0, 1}};
}

// The default values, in a state that holds nothing. False without memory for the clip.
static bool state_start(struct state *state, struct pixel_box bounds)
{
    *state = (struct state){
        .next = state->next,
        .ctm = affine_identity,
        .clip = clip_create(bounds),
        .fill = paint_black(),
        .stroke = paint_black(),
        .line_width = 1,
        .miter_limit = 10,
        .alpha = 1,
        .cap = kCGLineCapButt,
        .join = kCGLineJoinMiter,
        .blend_mode = kCGBlendModeNormal,
        .interpolation = kCGInterpolationDefault,
        .intent = kCGRenderingIntentDefault,
        .should_antialias = true,
    };
    return state->clip != NULL && state->fill.space != NULL && state->stroke.space != NULL;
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
    context->pattern_space = affine_identity;
    path_init(&context->path);
    if (state == NULL || !state_start(state, context->bounds) || context->raster == NULL) {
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

static void clip_set(CGContextRef c, struct clip *clip);

// Gives the state on top back.
static void state_pop(CGContextRef c)
{
    struct state *state = c->state;

    c->state = state->next;
    state_clear(state);
    state->next = c->free_states;
    c->free_states = state;
}

void context_restart(CGContextRef c, struct affine m)
{
    struct state old;

    path_reset(&c->path);
    c->has_empty_path = false;
    c->allows_antialiasing = true;
    while (c->state->next != NULL)
        state_pop(c);
    old = *c->state;
    if (!state_start(c->state, c->bounds))
        clip_set(c, NULL);
    c->state->ctm = m;
    c->pattern_space = m;
    state_clear(&old); // last: giving back a pattern may run the program's code
}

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
    CGPatternRetain(state->fill.pattern);
    CGPatternRetain(state->stroke.pattern);
    if (state->dash != NULL)
        atomic_fetch_add_explicit(&state->dash->references, 1, memory_order_relaxed);
    c->state = state;
}

void CGContextRestoreGState(CGContextRef c)
{
    if (!HAS_CONTEXT(c))
        return;
    if (c->state->next == NULL) {
        REPORT_MISUSE("no graphics state was saved");
        return;
    }
    state_pop(c);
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
        c->state->ctm = affine_scale(c->state->ctm, sx, sy);
}

void CGContextTranslateCTM(CGContextRef c, CGFloat tx, CGFloat ty)
{
    if (HAS_CONTEXT(c))
        c->state->ctm = affine_translate(c->state->ctm, tx, ty);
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

// The device space that callers see has its first row at the top, so y runs down. The engine's
// own device space (struct state) has y up.
static CGAffineTransform flip(CGContextRef c)
{
    return (CGAffineTransform){1, 0, 0, -1, 0, c->bounds.y1};
}

CGAffineTransform CGContextGetUserSpaceToDeviceSpaceTransform(CGContextRef c)
{
    struct affine rows;

    if (!HAS_CONTEXT(c))
        return CGAffineTransformIdentity;
    rows = affine_from(flip(c));
    return transform_from(affine_concat(&c->state->ctm, &rows));
}

// False when there is none. Points and rectangles then stay as they are; a size goes through the
// matrix itself, which is what CGAffineTransformInvert gives.
static bool device_to_user(CGContextRef c, CGAffineTransform *inverse)
{
    CGAffineTransform t = CGContextGetUserSpaceToDeviceSpaceTransform(c);

    *inverse = CGAffineTransformInvert(t);
    return t.a * t.d - t.b * t.c != 0;
}

CGPoint CGContextConvertPointToDeviceSpace(CGContextRef c, CGPoint point)
{
    return CGPointApplyAffineTransform(point, CGContextGetUserSpaceToDeviceSpaceTransform(c));
}

CGPoint CGContextConvertPointToUserSpace(CGContextRef c, CGPoint point)
{
    CGAffineTransform inverse;

    return device_to_user(c, &inverse) ? CGPointApplyAffineTransform(point, inverse) : point;
}

CGSize CGContextConvertSizeToDeviceSpace(CGContextRef c, CGSize size)
{
    return CGSizeApplyAffineTransform(size, CGContextGetUserSpaceToDeviceSpaceTransform(c));
}

CGSize CGContextConvertSizeToUserSpace(CGContextRef c, CGSize size)
{
    CGAffineTransform inverse;

    (void)device_to_user(c, &inverse);
    return CGSizeApplyAffineTransform(size, inverse);
}

CGRect CGContextConvertRectToDeviceSpace(CGContextRef c, CGRect rect)
{
    return CGRectApplyAffineTransform(rect, CGContextGetUserSpaceToDeviceSpaceTransform(c));
}

CGRect CGContextConvertRectToUserSpace(CGContextRef c, CGRect rect)
{
    CGAffineTransform inverse;

    return device_to_user(c, &inverse) ? CGRectApplyAffineTransform(rect, inverse) : rect;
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

// Limited to 0 to 1, as measured (coregraphics/gstate:alpha).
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

// `components` is NULL for the first colour of a space: black, or what is nearest to it. A pattern
// space has none, and nothing is painted until it gets a pattern.
static void paint_set_with(struct paint *paint, CGColorSpaceRef space, CGPatternRef pattern,
                           const CGFloat *components)
{
    size_t count = CGColorSpaceGetNumberOfComponents(space);
    CGPatternRef old = paint->pattern;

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
    paint->pattern = CGPatternRetain(pattern);
    CGPatternRelease(old); // may run the program's code
}

static void paint_set(struct paint *paint, CGColorSpaceRef space, const CGFloat *components)
{
    paint_set_with(paint, space, NULL, components);
}

static void paint_set_color(struct paint *paint, CGColorRef color)
{
    paint_set_with(paint, color->space, color->pattern, color->components);
}

// In the space that was set before, which must be one for such a pattern.
static void paint_set_pattern(struct paint *paint, CGPatternRef pattern, const CGFloat *components)
{
    if (!pattern_fits(pattern, paint->space) || components == NULL) {
        REPORT_MISUSE("the color space is not one for this pattern, or something is NULL");
        return;
    }
    paint_set_with(paint, paint->space, pattern, components);
}

void CGContextSetFillPattern(CGContextRef c, CGPatternRef pattern, const CGFloat *components)
{
    if (HAS_CONTEXT(c))
        paint_set_pattern(&c->state->fill, pattern, components);
}

void CGContextSetStrokePattern(CGContextRef c, CGPatternRef pattern, const CGFloat *components)
{
    if (HAS_CONTEXT(c))
        paint_set_pattern(&c->state->stroke, pattern, components);
}

void CGContextSetPatternPhase(CGContextRef c, CGSize phase)
{
    if (HAS_CONTEXT(c))
        c->state->pattern_phase = phase;
}

void CGContextSetFillColorWithColor(CGContextRef c, CGColorRef color)
{
    if (HAS_CONTEXT(c) && color != NULL)
        paint_set_color(&c->state->fill, color);
}

void CGContextSetStrokeColorWithColor(CGContextRef c, CGColorRef color)
{
    if (HAS_CONTEXT(c) && color != NULL)
        paint_set_color(&c->state->stroke, color);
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

// Numbers alone are no colour there.
static bool has_pattern_space(const struct paint *paint)
{
    if (!paint->space->is_pattern)
        return false;
    REPORT_MISUSE("the color space needs a pattern");
    return true;
}

void CGContextSetFillColor(CGContextRef c, const CGFloat *components)
{
    if (HAS_CONTEXT(c) && components != NULL && !has_pattern_space(&c->state->fill))
        paint_set(&c->state->fill, c->state->fill.space, components);
}

void CGContextSetStrokeColor(CGContextRef c, const CGFloat *components)
{
    if (HAS_CONTEXT(c) && components != NULL && !has_pattern_space(&c->state->stroke))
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

static void current_path_reset(CGContextRef c)
{
    path_reset(&c->path);
    c->has_empty_path = false;
}

void CGContextBeginPath(CGContextRef c)
{
    if (HAS_CONTEXT(c))
        current_path_reset(c);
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
// the arc is made there. Nothing can be made when the matrix has no inverse. Without a current
// point the context has a path afterwards, one without elements (coregraphics/gstate:no-point).
void CGContextAddArcToPoint(CGContextRef c, CGFloat x1, CGFloat y1, CGFloat x2, CGFloat y2,
                            CGFloat radius)
{
    if (!HAS_CONTEXT(c))
        return;
    if (has_point(c))
        (void)path_arc_to(&c->path, &c->state->ctm, x1, y1, x2, y2, radius);
    else
        c->has_empty_path = true;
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
    return CGPointApplyAffineTransform(CGPointMake(c->path.current.x, c->path.current.y),
                                       CGAffineTransformInvert(CGContextGetCTM(c)));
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

// The box is made in device space and then converted, so that it is larger than the path's own box
// in user space when the matrix turns.
CGRect CGContextGetPathBoundingBox(CGContextRef c)
{
    struct affine inverse;
    struct box box;

    if (!HAS_CONTEXT(c) || !affine_invert(c->state->ctm, &inverse) ||
        !path_control_box(&c->path, &box))
        return CGRectNull;
    return CGRectApplyAffineTransform(rect_from(box), transform_from(inverse));
}

CGPathRef CGContextCopyPath(CGContextRef c)
{
    struct path path;

    if (!HAS_CONTEXT(c) || (c->path.element_count == 0 && !c->has_empty_path) ||
        !path_in_user_space(c, &path))
        return NULL;
    return path_object_create(&path, false);
}

// ---- painting ----

// A flatness only makes curves coarser: 0.01 draws as the default does, and 1 does not
// (coregraphics/fill:circle).
static double tolerance(const struct state *state)
{
    return fmax(state->flatness, DRAW_TOLERANCE);
}

// Gives the raster the shape of a path that is mapped to device space by `m`, NULL if it is there
// already. False when nothing can be painted.
static bool raster_fill(CGContextRef c, const struct path *path, const struct affine *m)
{
    struct affine rows = context_rows(c);
    struct path_sink sink = raster_sink(c->raster);

    if (m != NULL)
        rows = affine_concat(m, &rows);
    return raster_begin(c->raster, clip_box(c->state->clip), context_antialiases(c)) &&
           path_flatten(path, &rows, tolerance(c->state), &sink);
}

static struct stroke_style current_style(const struct state *state, double width)
{
    return (struct stroke_style){
        .width = width,
        .cap = stroke_cap_from(state->cap),
        .join = stroke_join_from(state->join),
        .miter_limit = state->miter_limit,
        .dash = state->dash != NULL ? state->dash->lengths : NULL,
        .dash_count = state->dash != NULL ? state->dash->count : 0,
        .dash_phase = state->dash_phase,
    };
}

// Sends the stroke of the current path, mapped by `to` after the matrix, to `sink`: its outline
// (path_stroke) or its middle (path_stroke_center).
static bool stroke_current(CGContextRef c, const struct affine *to, double width,
                           const struct path_sink *sink, bool center)
{
    const struct state *state = c->state;
    struct stroke_style style = current_style(state, width);
    struct affine m = to != NULL ? affine_concat(&state->ctm, to) : state->ctm;
    struct path path;
    bool sent;

    if (!path_in_user_space(c, &path))
        return false;
    sent = (center ? path_stroke_center : path_stroke)(&path, &style, &m, tolerance(state), sink);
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
    struct affine rows = context_rows(c);
    struct affine m = affine_concat(&c->state->ctm, &rows);
    struct path_sink sink = raster_sink(c->raster);

    if (thin_applies(&m, width) && (c->thin != NULL || (c->thin = thin_create()) != NULL)) {
        struct stroke_style style = current_style(c->state, width);
        struct thin_pen pen = {width, path_stroke_share(&style, &m), style.cap != STROKE_CAP_BUTT};

        sink = thin_sink(c->thin);
        if (thin_begin(c->thin, &m, &pen, clip_box(c->state->clip), context_antialiases(c)) &&
            stroke_current(c, &rows, width, &sink, true))
            c->ops->paint_thin(c, &c->state->stroke);
        return;
    }
    if (raster_begin(c->raster, clip_box(c->state->clip), context_antialiases(c)) &&
        stroke_current(c, &rows, width, &sink, false))
        c->ops->paint_raster(c, FILL_WINDING, &c->state->stroke);
}

// A pattern's code may give back what the caller holds of the context. NULL when none can run.
static CGContextRef hold(CGContextRef c)
{
    return c->state->fill.pattern != NULL || c->state->stroke.pattern != NULL ? CGContextRetain(c)
                                                                              : NULL;
}

void CGContextDrawPath(CGContextRef c, CGPathDrawingMode mode)
{
    CGContextRef held;

    if (!HAS_CONTEXT(c))
        return;
    held = hold(c);
    if (mode == kCGPathFill || mode == kCGPathFillStroke)
        paint_fill(c, &c->path, NULL, FILL_WINDING);
    else if (mode == kCGPathEOFill || mode == kCGPathEOFillStroke)
        paint_fill(c, &c->path, NULL, FILL_EVEN_ODD);
    if (mode == kCGPathStroke || mode == kCGPathFillStroke || mode == kCGPathEOFillStroke)
        paint_stroke(c, c->state->line_width);
    current_path_reset(c);
    CGContextRelease(held);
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
    if (stroke_current(c, NULL, c->state->line_width, &sink, false)) {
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
    device = affine_apply(&c->state->ctm, (struct point){point.x, point.y});
    winding = path_winding(&c->path, NULL, device);
    if (mode == kCGPathFill || mode == kCGPathFillStroke)
        inside = winding != 0;
    else if (mode == kCGPathEOFill || mode == kCGPathEOFillStroke)
        inside = (winding & 1) != 0;
    if (inside || mode == kCGPathFill || mode == kCGPathEOFill)
        return inside;
    path_init(&outline);
    sink = path_sink_to(&outline);
    if (stroke_current(c, NULL, c->state->line_width, &sink, false))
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
    double x0 = rect.origin.x, x1 = x0 + rect.size.width;
    double y0 = rect.origin.y, y1 = y0 + rect.size.height;

    if (CGRectIsInfinite(rect)) {
        *box = (struct box){c->bounds.x0, c->bounds.y0, c->bounds.x1, c->bounds.y1};
        return true;
    }
    rows = context_rows(c);
    rows = affine_concat(m, &rows);
    // Without the products with 0, which are not numbers when a side is infinite.
    if (m->b == 0 && m->c == 0) {
        x0 = rows.a * x0 + rows.tx;
        x1 = rows.a * x1 + rows.tx;
        y0 = rows.d * y0 + rows.ty;
        y1 = rows.d * y1 + rows.ty;
    }
    else if (m->a == 0 && m->d == 0) {
        double left = rows.c * y0 + rows.tx, right = rows.c * y1 + rows.tx;

        y0 = rows.b * x0 + rows.ty;
        y1 = rows.b * x1 + rows.ty;
        x0 = left;
        x1 = right;
    }
    else
        return false;
    *box = (struct box){fmin(x0, x1), fmin(y0, y1), fmax(x0, x1), fmax(y0, y1)};
    return true;
}

// Each of these clears the current path, as documented.

void CGContextFillRects(CGContextRef c, const CGRect *rects, size_t count)
{
    CGContextRef held;
    struct box box;

    if (!HAS_CONTEXT(c))
        return;
    current_path_reset(c);
    if (rects == NULL || count == 0)
        return;
    if (count == 1 && !CGRectIsNull(rects[0]) && rect_to_box(c, rects[0], &box)) {
        held = hold(c);
        c->ops->paint_box(c, box, &c->state->fill, false);
        CGContextRelease(held);
        return;
    }
    // One shape: where two of the rectangles overlap the colour is painted once. Ours:
    // no probe fills such rectangles in one call.
    for (size_t i = 0; i < count; i++) {
        if (CGRectIsInfinite(rects[i])) {
            current_path_reset(c);
            CGContextFillRects(c, &rects[i], 1);
            return;
        }
        add_rect(&c->path, &c->state->ctm, rects[i]);
    }
    held = hold(c);
    paint_fill(c, &c->path, NULL, FILL_WINDING);
    current_path_reset(c);
    CGContextRelease(held);
}

void CGContextFillRect(CGContextRef c, CGRect rect)
{
    CGContextFillRects(c, &rect, 1);
}

void CGContextStrokeRectWithWidth(CGContextRef c, CGRect rect, CGFloat width)
{
    CGContextRef held;

    if (!HAS_CONTEXT(c))
        return;
    held = hold(c);
    current_path_reset(c);
    add_rect(&c->path, &c->state->ctm, rect);
    paint_stroke(c, width);
    current_path_reset(c);
    CGContextRelease(held);
}

void CGContextStrokeRect(CGContextRef c, CGRect rect)
{
    if (HAS_CONTEXT(c))
        CGContextStrokeRectWithWidth(c, rect, c->state->line_width);
}

// Not painting: the colour, the alpha and the blend mode have no part in it, the clip has (claim
// 63). It clears the current path as the others do (coregraphics/gstate:path).
void CGContextClearRect(CGContextRef c, CGRect rect)
{
    struct path path;
    struct box box;

    if (!HAS_CONTEXT(c))
        return;
    current_path_reset(c);
    if (CGRectIsNull(rect))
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

// Without a path the clip stays as it is (coregraphics/gstate:fill-empty).
static void clip_to_path(CGContextRef c, enum fill_rule rule)
{
    struct box box = {0, 0, 0, 0};

    if (c->path.element_count == 0)
        return;
    // From device space to rows. The points that bend curves count, which is a choice.
    if (path_is_rect(&c->path, &box) || path_control_box(&c->path, &box))
        box = (struct box){box.x0, c->bounds.y1 - box.y1, box.x1, c->bounds.y1 - box.y0};
    if (path_is_rect(&c->path, NULL))
        clip_set(c, clip_intersect_rect(c->state->clip, box, context_antialiases(c)));
    else if (raster_fill(c, &c->path, NULL))
        clip_set(c, clip_intersect_raster(c->state->clip, c->raster, rule, box));
    else
        clip_set(c, NULL);
    current_path_reset(c);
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

// Null rectangles and those with a NaN are left out, and without any other the clip stays as it is
// (coregraphics/clip:empty, rects).
static bool rect_is_none(CGRect rect)
{
    return CGRectIsNull(rect) || isnan(rect.origin.x) || isnan(rect.origin.y) ||
           isnan(rect.size.width) || isnan(rect.size.height);
}

void CGContextClipToRects(CGContextRef c, const CGRect *rects, size_t count)
{
    struct box few[16], *boxes = few;
    size_t used = 0;
    bool all_boxes = true;

    if (!HAS_CONTEXT(c))
        return;
    current_path_reset(c);
    if (rects == NULL)
        count = 0;
    if (count > sizeof(few) / sizeof(few[0]))
        boxes = calloc(count, sizeof(*boxes));
    if (boxes == NULL) {
        clip_set(c, NULL);
        return;
    }
    for (size_t i = 0; i < count && all_boxes; i++)
        if (!rect_is_none(rects[i]))
            all_boxes = rect_to_box(c, rects[i], &boxes[used++]);
    if (all_boxes) {
        if (used > 0)
            clip_set(
                c, used == 1
                       ? clip_intersect_rect(c->state->clip, boxes[0], context_antialiases(c))
                       : clip_intersect_rects(c->state->clip, boxes, used, context_antialiases(c)));
    }
    else {
        bool everything = false;

        for (size_t i = 0; i < count; i++) {
            if (rect_is_none(rects[i]))
                continue;
            everything = everything || CGRectIsInfinite(rects[i]);
            add_rect(&c->path, &c->state->ctm, rects[i]);
        }
        if (!everything)
            clip_to_path(c, FILL_WINDING);
        current_path_reset(c);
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
    struct box box;

    if (!HAS_CONTEXT(c) || !clip_outline(c->state->clip, &box))
        return CGRectNull;
    return CGContextConvertRectToUserSpace(
        c, CGRectMake(box.x0, box.y0, box.x1 - box.x0, box.y1 - box.y0));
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
