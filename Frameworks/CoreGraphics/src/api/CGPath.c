// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Paths as objects. Claims 33 to 41 of Docs/spec/CoreGraphics.md; the work is in src/path.

#include <string.h>

#include "objects.h"

static void path_object_finalize(CFTypeRef cf)
{
    path_destroy(&((struct CGPath *)cf)->path);
}

static Boolean path_object_equal(CFTypeRef cf1, CFTypeRef cf2)
{
    return path_equal(&((const struct CGPath *)cf1)->path, &((const struct CGPath *)cf2)->path);
}

static CFHashCode path_object_hash(CFTypeRef cf)
{
    const struct path *path = &((const struct CGPath *)cf)->path;
    CFHashCode hash = path->element_count;

    for (size_t i = 0; i < path->point_count; i++)
        hash = hash_double(hash_double(hash, path->points[i].x), path->points[i].y);
    return hash;
}

static CFStringRef path_object_describe(CFTypeRef cf)
{
    const struct CGPath *object = cf;

    return CFStringCreateWithFormat(NULL, NULL, CFSTR("<CGPath %p> (%s%lu elements)"), cf,
                                    object->mutable ? "mutable, " : "",
                                    (unsigned long)object->path.element_count);
}

static const CFRuntimeClass path_class = {
    .className = "CGPath",
    .finalize = path_object_finalize,
    .equal = path_object_equal,
    .hash = path_object_hash,
    .copyDebugDesc = path_object_describe,
};

static CFTypeID path_type;
static pthread_once_t path_once = PTHREAD_ONCE_INIT;

static void path_register(void)
{
    path_type = _CFRuntimeRegisterClass(&path_class);
}

CFTypeID CGPathGetTypeID(void)
{
    pthread_once(&path_once, path_register);
    return path_type;
}

CGPathRef CGPathRetain(CGPathRef path)
{
    if (path != NULL)
        CFRetain(path);
    return path;
}

void CGPathRelease(CGPathRef path)
{
    if (path != NULL)
        CFRelease(path);
}

// A transform from the caller, NULL allowed.
static const struct affine *affine_optional(const CGAffineTransform *m, struct affine *storage)
{
    if (m == NULL)
        return NULL;
    *storage = affine_from(*m);
    return storage;
}

// ---- making ----

struct CGPath *path_object_create(struct path *path, bool mutable)
{
    struct CGPath *object = object_create(CGPathGetTypeID(), sizeof(*object));

    if (object == NULL) {
        path_destroy(path);
        return NULL;
    }
    object->path = *path;
    object->mutable = mutable;
    path_init(path);
    return object;
}

static struct CGPath *create_copy(CGPathRef from, const CGAffineTransform *transform, bool mutable)
{
    struct affine m;
    struct path path;

    if (from == NULL)
        return NULL;
    path_init(&path);
    if (!path_copy(&path, &from->path, affine_optional(transform, &m))) {
        path_destroy(&path);
        return NULL;
    }
    return path_object_create(&path, mutable);
}

CGMutablePathRef CGPathCreateMutable(void)
{
    struct path path;

    path_init(&path);
    return path_object_create(&path, true);
}

// A new object also for an immutable path (coregraphics/path:copy, case copy-of-immutable).
CGPathRef CGPathCreateCopy(CGPathRef path)
{
    return create_copy(path, NULL, false);
}

CGPathRef CGPathCreateCopyByTransformingPath(CGPathRef path, const CGAffineTransform *transform)
{
    return create_copy(path, transform, false);
}

CGMutablePathRef CGPathCreateMutableCopy(CGPathRef path)
{
    return create_copy(path, NULL, true);
}

CGMutablePathRef CGPathCreateMutableCopyByTransformingPath(CGPathRef path,
                                                           const CGAffineTransform *transform)
{
    return create_copy(path, transform, true);
}

CGPathRef CGPathCreateWithRect(CGRect rect, const CGAffineTransform *transform)
{
    CGMutablePathRef path = CGPathCreateMutable();

    if (path != NULL) {
        CGPathAddRect(path, transform, rect);
        path->mutable = false;
    }
    return path;
}

CGPathRef CGPathCreateWithEllipseInRect(CGRect rect, const CGAffineTransform *transform)
{
    CGMutablePathRef path = CGPathCreateMutable();

    if (path != NULL) {
        CGPathAddEllipseInRect(path, transform, rect);
        path->mutable = false;
    }
    return path;
}

CGPathRef CGPathCreateWithRoundedRect(CGRect rect, CGFloat cornerWidth, CGFloat cornerHeight,
                                      const CGAffineTransform *transform)
{
    CGMutablePathRef path = CGPathCreateMutable();

    if (path != NULL) {
        CGPathAddRoundedRect(path, transform, rect, cornerWidth, cornerHeight);
        path->mutable = false;
    }
    return path;
}

CGPathRef CGPathCreateCopyByDashingPath(CGPathRef path, const CGAffineTransform *transform,
                                        CGFloat phase, const CGFloat *lengths, size_t count)
{
    struct affine m;
    struct path dashed;

    if (path == NULL)
        return NULL;
    path_init(&dashed);
    if (!path_dash(&dashed, &path->path, lengths, lengths != NULL ? count : 0, phase,
                   affine_optional(transform, &m))) {
        path_destroy(&dashed);
        return NULL;
    }
    dashed.derived = true;
    return path_object_create(&dashed, false);
}

CGPathRef CGPathCreateCopyByStrokingPath(CGPathRef path, const CGAffineTransform *transform,
                                         CGFloat lineWidth, CGLineCap lineCap, CGLineJoin lineJoin,
                                         CGFloat miterLimit)
{
    struct stroke_style style = {.width = lineWidth,
                                 .cap = stroke_cap_from(lineCap),
                                 .join = stroke_join_from(lineJoin),
                                 .miter_limit = miterLimit};
    struct affine m;
    struct path outline;
    struct path_sink sink;

    if (path == NULL)
        return NULL;
    path_init(&outline);
    sink = path_sink_to(&outline);
    if (!path_stroke(&path->path, &style, affine_optional(transform, &m), 0, &sink)) {
        path_destroy(&outline);
        return NULL;
    }
    outline.derived = true;
    return path_object_create(&outline, false);
}

CGPathRef CGPathCreateCopyByFlattening(CGPathRef path, CGFloat flatteningThreshold)
{
    struct path flat;
    struct path_sink sink;

    if (path == NULL)
        return NULL;
    path_init(&flat);
    sink = path_sink_to(&flat);
    if (!path_flatten_evenly(&path->path, flatteningThreshold, &sink)) {
        path_destroy(&flat);
        return NULL;
    }
    flat.derived = path->path.derived;
    return path_object_create(&flat, false);
}

bool CGPathEqualToPath(CGPathRef path1, CGPathRef path2)
{
    return path1 == path2 ||
           (path1 != NULL && path2 != NULL && path_equal(&path1->path, &path2->path));
}

// ---- building ----

// False, with a report, for a path that may not change.
static bool may_change(CGMutablePathRef path)
{
    if (path != NULL && path->mutable)
        return true;
    REPORT_MISUSE(path == NULL ? "the path is NULL" : "the path is immutable");
    return false;
}

// Without memory a builder leaves the path as it was: the functions have no way to say so.
#define BUILD(path, transform, call)                                                               \
    do {                                                                                           \
        struct affine storage;                                                                     \
        const struct affine *m = affine_optional((transform), &storage);                           \
        if (may_change(path))                                                                      \
            (void)(call);                                                                          \
    } while (0)

void CGPathMoveToPoint(CGMutablePathRef path, const CGAffineTransform *m_, CGFloat x, CGFloat y)
{
    BUILD(path, m_, path_move(&path->path, m, x, y));
}

void CGPathAddLineToPoint(CGMutablePathRef path, const CGAffineTransform *m_, CGFloat x, CGFloat y)
{
    BUILD(path, m_, path_line(&path->path, m, x, y));
}

void CGPathAddQuadCurveToPoint(CGMutablePathRef path, const CGAffineTransform *m_, CGFloat cpx,
                               CGFloat cpy, CGFloat x, CGFloat y)
{
    BUILD(path, m_, path_quad(&path->path, m, cpx, cpy, x, y));
}

void CGPathAddCurveToPoint(CGMutablePathRef path, const CGAffineTransform *m_, CGFloat cp1x,
                           CGFloat cp1y, CGFloat cp2x, CGFloat cp2y, CGFloat x, CGFloat y)
{
    BUILD(path, m_, path_cubic(&path->path, m, cp1x, cp1y, cp2x, cp2y, x, y));
}

void CGPathCloseSubpath(CGMutablePathRef path)
{
    if (may_change(path))
        (void)path_close(&path->path);
}

// A null rectangle is added like any other: its corners are infinite (coregraphics/path:build).
void CGPathAddRect(CGMutablePathRef path, const CGAffineTransform *m_, CGRect rect)
{
    BUILD(
        path, m_,
        path_rect(&path->path, m, rect.origin.x, rect.origin.y, rect.size.width, rect.size.height));
}

void CGPathAddRects(CGMutablePathRef path, const CGAffineTransform *m, const CGRect *rects,
                    size_t count)
{
    for (size_t i = 0; rects != NULL && i < count; i++)
        CGPathAddRect(path, m, rects[i]);
}

void CGPathAddLines(CGMutablePathRef path, const CGAffineTransform *m, const CGPoint *points,
                    size_t count)
{
    if (points == NULL || count == 0)
        return;
    CGPathMoveToPoint(path, m, points[0].x, points[0].y);
    for (size_t i = 1; i < count; i++)
        CGPathAddLineToPoint(path, m, points[i].x, points[i].y);
}

void CGPathAddEllipseInRect(CGMutablePathRef path, const CGAffineTransform *m_, CGRect rect)
{
    BUILD(path, m_,
          path_ellipse(&path->path, m, rect.origin.x, rect.origin.y, rect.size.width,
                       rect.size.height));
}

void CGPathAddRoundedRect(CGMutablePathRef path, const CGAffineTransform *transform, CGRect rect,
                          CGFloat cornerWidth, CGFloat cornerHeight)
{
    BUILD(path, transform,
          path_round_rect(&path->path, m, rect.origin.x, rect.origin.y, rect.size.width,
                          rect.size.height, cornerWidth, cornerHeight));
}

void CGPathAddRelativeArc(CGMutablePathRef path, const CGAffineTransform *matrix, CGFloat x,
                          CGFloat y, CGFloat radius, CGFloat startAngle, CGFloat delta)
{
    BUILD(path, matrix, path_relative_arc(&path->path, m, x, y, radius, startAngle, delta));
}

void CGPathAddArc(CGMutablePathRef path, const CGAffineTransform *m_, CGFloat x, CGFloat y,
                  CGFloat radius, CGFloat startAngle, CGFloat endAngle, bool clockwise)
{
    BUILD(path, m_, path_arc(&path->path, m, x, y, radius, startAngle, endAngle, clockwise));
}

void CGPathAddArcToPoint(CGMutablePathRef path, const CGAffineTransform *m_, CGFloat x1, CGFloat y1,
                         CGFloat x2, CGFloat y2, CGFloat radius)
{
    BUILD(path, m_, path_arc_to(&path->path, m, x1, y1, x2, y2, radius));
}

void CGPathAddPath(CGMutablePathRef path1, const CGAffineTransform *m_, CGPathRef path2)
{
    if (path2 != NULL)
        BUILD(path1, m_, path_append(&path1->path, m, &path2->path));
}

// ---- asking ----

// The rectangle of a path that was added as one. Its size does not follow from its corners when
// these are not finite.
static CGRect added_rect(const struct path *path)
{
    return CGRectMake(path->rect_origin.x, path->rect_origin.y, path->rect_size.x,
                      path->rect_size.y);
}

bool CGPathIsEmpty(CGPathRef path)
{
    return path == NULL || (path->path.element_count == 0 && !path->path.derived);
}

bool CGPathIsRect(CGPathRef path, CGRect *rect)
{
    struct box box;

    if (path == NULL || !path_is_rect(&path->path, &box))
        return false;
    if (rect != NULL)
        *rect = path->path.is_rect ? added_rect(&path->path) : rect_from(box);
    return true;
}

CGPoint CGPathGetCurrentPoint(CGPathRef path)
{
    if (path == NULL || !path->path.has_current)
        return CGPointZero;
    return CGPointMake(path->path.current.x, path->path.current.y);
}

// Two sides at the same infinite place are no distance apart.
static CGRect rect_of_box(struct box box)
{
    return CGRectMake(box.x0, box.y0, box.x1 == box.x0 ? 0 : box.x1 - box.x0,
                      box.y1 == box.y0 ? 0 : box.y1 - box.y0);
}

CGRect CGPathGetBoundingBox(CGPathRef path)
{
    struct box box;

    if (path != NULL && path->path.is_rect)
        return added_rect(&path->path);
    return path != NULL && path_control_box(&path->path, &box) ? rect_of_box(box) : CGRectNull;
}

CGRect CGPathGetPathBoundingBox(CGPathRef path)
{
    struct CGPath *object = (struct CGPath *)path; // only the remembered box is written
    struct box box;
    CGRect rect;
    int unknown = 0;

    if (path == NULL)
        return CGRectNull;
    if (path->path.is_rect)
        return added_rect(&path->path);
    if (!path->mutable && atomic_load_explicit(&object->box_state, memory_order_acquire) == 2)
        return path->box;
    rect = path_tight_box(&path->path, &box) ? rect_of_box(box) : CGRectNull;
    if (!path->mutable &&
        atomic_compare_exchange_strong_explicit(&object->box_state, &unknown, 1,
                                                memory_order_relaxed, memory_order_relaxed)) {
        object->box = rect;
        atomic_store_explicit(&object->box_state, 2, memory_order_release);
    }
    return rect;
}

bool CGPathContainsPoint(CGPathRef path, const CGAffineTransform *m, CGPoint point, bool eoFill)
{
    struct affine storage;
    int winding;

    if (path == NULL)
        return false;
    winding =
        path_winding(&path->path, affine_optional(m, &storage), (struct point){point.x, point.y});
    return eoFill ? (winding & 1) != 0 : winding != 0;
}

// ---- walking ----

// Gives the elements in order.
static void path_walk(CGPathRef path, void (*give)(void *context, const CGPathElement *element),
                      void *context)
{
    static const CGPathElementType types[] = {
        [PATH_MOVE] = kCGPathElementMoveToPoint,
        [PATH_LINE] = kCGPathElementAddLineToPoint,
        [PATH_QUAD] = kCGPathElementAddQuadCurveToPoint,
        [PATH_CUBIC] = kCGPathElementAddCurveToPoint,
        [PATH_CLOSE] = kCGPathElementCloseSubpath,
    };
    const struct point *next = path->path.points;

    for (size_t i = 0; i < path->path.element_count; i++) {
        uint8_t type = path->path.elements[i];
        CGPoint points[3]; // the receiver's own copy, which it may change
        CGPathElement element = {types[type], points};

        for (int k = 0; k < path_element_points[type]; k++, next++)
            points[k] = CGPointMake(next->x, next->y);
        give(context, &element);
    }
}

struct applier {
    CGPathApplierFunction function;
    void *info;
};

static void give_to_function(void *context, const CGPathElement *element)
{
    const struct applier *applier = context;

    applier->function(applier->info, element);
}

void CGPathApply(CGPathRef path, void *info, CGPathApplierFunction function)
{
    struct applier applier = {function, info};

    if (path != NULL && function != NULL)
        path_walk(path, give_to_function, &applier);
}

#if __BLOCKS__
static void give_to_block(void *context, const CGPathElement *element)
{
    (*(CGPathApplyBlock *)context)(element);
}

void CGPathApplyWithBlock(CGPathRef path, CGPathApplyBlock block)
{
    if (path != NULL && block != NULL)
        path_walk(path, give_to_block, &block);
}
#endif
