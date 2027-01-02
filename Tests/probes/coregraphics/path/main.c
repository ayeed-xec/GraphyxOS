// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Which elements each CGPath builder appends, with exact coordinates, and what the
// queries and the derived paths (transformed, dashed, stroked, flattened) answer: on
// ordinary input and on empty paths, missing current points, odd rectangles and angles.

#include "../cg.h"

#include <limits.h>

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))
#define PI 3.14159265358979323846

static CGRect R(double x, double y, double w, double h)
{
    CGRect rect = {{x, y}, {w, h}};
    return rect;
}

// One line per element, then one line about the whole path. Of a long path only the
// first `head` and the last `tail` elements are printed; the count is always complete.
struct walk {
    const char *check, *name;
    long index, count, head, tail;
    bool print;
};

static void visit(void *info, const CGPathElement *element)
{
    static const char *const names[] = {"move", "line", "quad", "cubic", "close"};
    static const int points[] = {1, 1, 2, 3, 0};
    struct walk *walk = info;
    long i = walk->index++;
    char a[256], b[256], c[256];
    int type = (int)element->type;

    if (!walk->print || !(i < walk->head || i >= walk->count - walk->tail))
        return;
    if (type < 0 || type > 4) {
        probe_note(walk->check, "case=%s i=%ld type=%d", walk->name, i, type);
        return;
    }
    switch (points[type]) {
    case 0:
        probe_note(walk->check, "case=%s i=%ld type=%s", walk->name, i, names[type]);
        break;
    case 1:
        probe_note(walk->check, "case=%s i=%ld type=%s p0=%s", walk->name, i, names[type],
                   cg_point(a, element->points[0]));
        break;
    case 2:
        probe_note(walk->check, "case=%s i=%ld type=%s p0=%s p1=%s", walk->name, i, names[type],
                   cg_point(a, element->points[0]), cg_point(b, element->points[1]));
        break;
    default:
        probe_note(walk->check, "case=%s i=%ld type=%s p0=%s p1=%s p2=%s", walk->name, i,
                   names[type], cg_point(a, element->points[0]), cg_point(b, element->points[1]),
                   cg_point(c, element->points[2]));
        break;
    }
}

static void dump_some(const char *check, const char *name, CGPathRef path, long head, long tail)
{
    struct walk walk = {check, name, 0, 0, head, tail, false};
    char a[256], b[256], c[256], d[256];
    CGRect rect = R(7, 7, 7, 7);
    bool is_rect;

    if (path == NULL) {
        probe_note(check, "case=%s path=null", name);
        return;
    }
    CGPathApply(path, &walk, visit);
    walk.count = walk.index;
    walk.index = 0;
    walk.print = true;
    CGPathApply(path, &walk, visit);
    is_rect = CGPathIsRect(path, &rect);
    probe_note(check, "case=%s count=%ld empty=%d current=%s box=%s pathbox=%s isrect=%d rect=%s",
               name, walk.count, (int)CGPathIsEmpty(path), cg_point(a, CGPathGetCurrentPoint(path)),
               cg_rect(b, CGPathGetBoundingBox(path)), cg_rect(c, CGPathGetPathBoundingBox(path)),
               (int)is_rect, cg_rect(d, rect));
}

static void dump(const char *check, const char *name, CGPathRef path)
{
    dump_some(check, name, path, LONG_MAX, 0);
}

// The path under construction and the transform every builder call is given.
static CGMutablePathRef P;
static const CGAffineTransform *M;
static const CGAffineTransform scale_and_move = {2, 0, 0, 3, 100, 200};

static void mv(double x, double y)
{
    CGPathMoveToPoint(P, M, x, y);
}

static void ln(double x, double y)
{
    CGPathAddLineToPoint(P, M, x, y);
}

static void qd(double cx, double cy, double x, double y)
{
    CGPathAddQuadCurveToPoint(P, M, cx, cy, x, y);
}

static void cv(double c1x, double c1y, double c2x, double c2y, double x, double y)
{
    CGPathAddCurveToPoint(P, M, c1x, c1y, c2x, c2y, x, y);
}

static void cl(void)
{
    CGPathCloseSubpath(P);
}

static void rc(double x, double y, double w, double h)
{
    CGPathAddRect(P, M, R(x, y, w, h));
}

static CGMutablePathRef make(void (*build)(void))
{
    CGMutablePathRef made = CGPathCreateMutable();

    must(made != NULL, "CGPathCreateMutable");
    P = made;
    build();
    P = NULL;
    return made;
}

// One case: a fresh mutable path, the builder, the dump. In a child when the builder
// might end the process.
static const char *run_check, *run_name;
static void (*run_build)(void);

static void run_body(void)
{
    CGMutablePathRef path = make(run_build);

    dump(run_check, run_name, path);
    CGPathRelease(path);
}

static void run(const char *check, const char *name, void (*build)(void), bool child)
{
    run_check = check;
    run_name = name;
    run_build = build;
    if (child)
        cg_child(check, name, run_body);
    else
        run_body();
}

struct build_case {
    const char *name;
    void (*build)(void);
    bool child;
    bool transformed; // also run in the `transform` check
};

static void run_all(const char *check, const struct build_case *cases, size_t count)
{
    for (size_t i = 0; i < count; i++)
        run(check, cases[i].name, cases[i].build, cases[i].child);
}

// ---- build

static void b_empty(void) {}

static void b_move(void)
{
    mv(1, 2);
}

static void b_move_move(void)
{
    mv(1, 2);
    mv(3, 4);
}

static void b_move_move_line(void)
{
    mv(1, 2);
    mv(3, 4);
    ln(5, 6);
}

static void b_line_first(void)
{
    ln(5, 6);
}

static void b_quad_first(void)
{
    qd(1, 2, 5, 6);
}

static void b_curve_first(void)
{
    cv(1, 2, 3, 4, 5, 6);
}

static void b_lines(void)
{
    mv(0, 0);
    ln(10, 0);
    ln(10, 10);
    ln(0, 10);
}

static void b_line_same_point(void)
{
    mv(1, 2);
    ln(1, 2);
    ln(1, 2);
}

static void b_quad(void)
{
    mv(0, 0);
    qd(5, 10, 10, 0);
}

static void b_cubic(void)
{
    mv(0, 0);
    cv(0, 10, 10, 10, 10, 0);
}

static void b_close_line(void)
{
    mv(1, 2);
    ln(10, 2);
    ln(10, 10);
    cl();
    ln(20, 20);
}

static void b_close_close(void)
{
    mv(1, 2);
    ln(10, 2);
    ln(10, 10);
    cl();
    cl();
}

static void b_close_close_line(void)
{
    mv(1, 2);
    ln(10, 2);
    cl();
    cl();
    ln(20, 20);
}

static void b_close_empty(void)
{
    cl();
}

static void b_close_empty_line(void)
{
    cl();
    ln(3, 4);
}

static void b_move_close(void)
{
    mv(1, 2);
    cl();
}

static void b_move_close_move(void)
{
    mv(1, 2);
    ln(5, 6);
    cl();
    mv(7, 8);
}

static void b_rect(void)
{
    rc(10, 20, 30, 40);
}

static void b_rect_negative(void)
{
    rc(40, 60, -30, -40);
}

static void b_rect_negative_width(void)
{
    rc(40, 20, -30, 40);
}

static void b_rect_negative_height(void)
{
    rc(10, 60, 30, -40);
}

static void b_rect_zero(void)
{
    rc(10, 20, 0, 0);
}

static void b_rect_zero_width(void)
{
    rc(10, 20, 0, 40);
}

static void b_rect_null(void)
{
    CGPathAddRect(P, M, CGRectNull);
}

static void b_rect_infinite(void)
{
    CGPathAddRect(P, M, CGRectInfinite);
}

static void b_rect_after_line(void)
{
    mv(1, 1);
    ln(2, 2);
    rc(10, 20, 30, 40);
}

static void b_rect_then_line(void)
{
    rc(10, 20, 30, 40);
    ln(50, 50);
}

static void b_rects(void)
{
    const CGRect rects[] = {R(0, 0, 1, 2), R(10, 20, -3, 4), R(5, 5, 0, 0)};
    CGPathAddRects(P, M, rects, COUNT(rects));
}

static void b_rects_none(void)
{
    const CGRect rects[] = {R(0, 0, 1, 2)};
    CGPathAddRects(P, M, rects, 0);
}

static const CGPoint three_points[] = {{1, 2}, {3, 4}, {5, 0}};

static void b_add_lines_0(void)
{
    CGPathAddLines(P, M, three_points, 0);
}

static void b_add_lines_1(void)
{
    CGPathAddLines(P, M, three_points, 1);
}

static void b_add_lines_3(void)
{
    CGPathAddLines(P, M, three_points, 3);
}

static void b_add_lines_after_line(void)
{
    mv(9, 9);
    ln(8, 8);
    CGPathAddLines(P, M, three_points, 3);
}

static void b_ellipse(void)
{
    CGPathAddEllipseInRect(P, M, R(0, 0, 20, 10));
}

static void b_ellipse_square(void)
{
    CGPathAddEllipseInRect(P, M, R(-1, -1, 2, 2));
}

static void b_ellipse_negative(void)
{
    CGPathAddEllipseInRect(P, M, R(20, 10, -20, -10));
}

static void b_ellipse_zero_width(void)
{
    CGPathAddEllipseInRect(P, M, R(5, 0, 0, 10));
}

static void b_ellipse_null(void)
{
    CGPathAddEllipseInRect(P, M, CGRectNull);
}

static void b_ellipse_after_line(void)
{
    mv(50, 50);
    ln(60, 60);
    CGPathAddEllipseInRect(P, M, R(0, 0, 20, 10));
}

static void b_rounded_0(void)
{
    CGPathAddRoundedRect(P, M, R(0, 0, 20, 10), 0, 0);
}

static void b_rounded_small(void)
{
    CGPathAddRoundedRect(P, M, R(0, 0, 20, 10), 2, 1);
}

static void b_rounded_one_zero(void)
{
    CGPathAddRoundedRect(P, M, R(0, 0, 20, 10), 2, 0);
}

static void b_rounded_half(void)
{
    CGPathAddRoundedRect(P, M, R(0, 0, 20, 10), 10, 5);
}

static void b_rounded_half_width(void)
{
    CGPathAddRoundedRect(P, M, R(0, 0, 20, 10), 10, 2);
}

static void b_rounded_negative_rect(void)
{
    CGPathAddRoundedRect(P, M, R(20, 10, -20, -10), 2, 1);
}

static void b_rounded_over_width(void)
{
    CGPathAddRoundedRect(P, M, R(0, 0, 20, 10), 10.5, 1);
}

static void b_rounded_over_height(void)
{
    CGPathAddRoundedRect(P, M, R(0, 0, 20, 10), 2, 5.5);
}

static void b_rounded_negative_radius(void)
{
    CGPathAddRoundedRect(P, M, R(0, 0, 20, 10), -2, -1);
}

static void b_rounded_null(void)
{
    CGPathAddRoundedRect(P, M, CGRectNull, 0, 0);
}

static const struct build_case build_cases[] = {
    {"empty", b_empty, false, false},
    {"move", b_move, false, true},
    {"move-move", b_move_move, false, false},
    {"move-move-line", b_move_move_line, false, false},
    {"line-first", b_line_first, true, false},
    {"quad-first", b_quad_first, true, false},
    {"curve-first", b_curve_first, true, false},
    {"lines", b_lines, false, true},
    {"line-same-point", b_line_same_point, false, false},
    {"quad", b_quad, false, true},
    {"cubic", b_cubic, false, true},
    {"close-line", b_close_line, false, true},
    {"close-close", b_close_close, false, false},
    {"close-close-line", b_close_close_line, false, false},
    {"close-empty", b_close_empty, true, false},
    {"close-empty-line", b_close_empty_line, true, false},
    {"move-close", b_move_close, false, false},
    {"move-close-move", b_move_close_move, false, false},
    {"rect", b_rect, false, true},
    {"rect-negative", b_rect_negative, false, true},
    {"rect-negative-width", b_rect_negative_width, false, false},
    {"rect-negative-height", b_rect_negative_height, false, false},
    {"rect-zero", b_rect_zero, false, false},
    {"rect-zero-width", b_rect_zero_width, false, false},
    {"rect-null", b_rect_null, true, true},
    {"rect-infinite", b_rect_infinite, true, true},
    {"rect-after-line", b_rect_after_line, false, false},
    {"rect-then-line", b_rect_then_line, false, false},
    {"rects", b_rects, false, true},
    {"rects-none", b_rects_none, false, false},
    {"add-lines-0", b_add_lines_0, false, false},
    {"add-lines-1", b_add_lines_1, false, false},
    {"add-lines-3", b_add_lines_3, false, true},
    {"add-lines-after-line", b_add_lines_after_line, false, false},
    {"ellipse", b_ellipse, false, true},
    {"ellipse-square", b_ellipse_square, false, false},
    {"ellipse-negative", b_ellipse_negative, false, false},
    {"ellipse-zero-width", b_ellipse_zero_width, false, false},
    {"ellipse-null", b_ellipse_null, true, false},
    {"ellipse-after-line", b_ellipse_after_line, false, false},
    {"rounded-0", b_rounded_0, false, false},
    {"rounded-small", b_rounded_small, false, true},
    {"rounded-one-zero", b_rounded_one_zero, false, false},
    {"rounded-half", b_rounded_half, false, false},
    {"rounded-half-width", b_rounded_half_width, false, false},
    {"rounded-negative-rect", b_rounded_negative_rect, true, false},
    {"rounded-over-width", b_rounded_over_width, true, false},
    {"rounded-over-height", b_rounded_over_height, true, false},
    {"rounded-negative-radius", b_rounded_negative_radius, true, false},
    {"rounded-null", b_rounded_null, true, false},
};

// The three Create functions: the same dump of what they return.
static int create_kind;
static CGRect create_rect;
static double create_w, create_h;
static const char *create_check, *create_name;

static void create_body(void)
{
    CGPathRef path = create_kind == 0 ? CGPathCreateWithRect(create_rect, M)
                     : create_kind == 1
                         ? CGPathCreateWithEllipseInRect(create_rect, M)
                         : CGPathCreateWithRoundedRect(create_rect, create_w, create_h, M);
    dump(create_check, create_name, path);
    CGPathRelease(path);
}

static void create(const char *check, const char *name, int kind, CGRect rect, double w, double h,
                   bool child)
{
    create_check = check;
    create_name = name;
    create_kind = kind;
    create_rect = rect;
    create_w = w;
    create_h = h;
    if (child)
        cg_child(check, name, create_body);
    else
        create_body();
}

static void check_build(void)
{
    run_all("build", build_cases, COUNT(build_cases));
    create("build", "create-rect", 0, R(10, 20, 30, 40), 0, 0, false);
    create("build", "create-rect-negative", 0, R(40, 60, -30, -40), 0, 0, false);
    create("build", "create-rect-zero", 0, R(10, 20, 0, 0), 0, 0, false);
    create("build", "create-rect-null", 0, CGRectNull, 0, 0, true);
    create("build", "create-ellipse", 1, R(0, 0, 20, 10), 0, 0, false);
    create("build", "create-ellipse-negative", 1, R(20, 10, -20, -10), 0, 0, false);
    create("build", "create-rounded-0", 2, R(0, 0, 20, 10), 0, 0, false);
    create("build", "create-rounded-small", 2, R(0, 0, 20, 10), 2, 1, false);
    create("build", "create-rounded-half", 2, R(0, 0, 20, 10), 10, 5, false);
    create("build", "create-rounded-over", 2, R(0, 0, 20, 10), 10.5, 1, true);
}

// ---- arc

enum { ARC, RELATIVE, TO_POINT };

struct arc_case {
    const char *name;
    int kind;
    bool pre; // a MoveToPoint(px, py) first
    double px, py;
    // ARC: x, y, radius, start, end. RELATIVE: x, y, radius, start, delta.
    // TO_POINT: x1, y1, x2, y2, radius.
    double v[5];
    bool clockwise;
    bool child;
    bool transformed;
};

static const struct arc_case arc_cases[] = {
    {"quarter", ARC, false, 0, 0, {0, 0, 1, 0, PI / 2}, false, false, true},
    {"quarter-clockwise", ARC, false, 0, 0, {0, 0, 1, 0, PI / 2}, true, false, false},
    {"quarter-offset-r5", ARC, false, 0, 0, {10, 20, 5, 0, PI / 2}, false, false, false},
    {"one-radian", ARC, false, 0, 0, {0, 0, 1, 0, 1}, false, false, false},
    {"just-over-quarter", ARC, false, 0, 0, {0, 0, 1, 0, PI / 2 + 0.01}, false, false, false},
    {"half", ARC, false, 0, 0, {0, 0, 1, 0, PI}, false, false, false},
    {"three-quarters", ARC, false, 0, 0, {0, 0, 1, 0, 3 * PI / 2}, false, false, false},
    {"start-pi/4-half", ARC, false, 0, 0, {0, 0, 1, PI / 4, 5 * PI / 4}, false, false, false},
    {"full", ARC, false, 0, 0, {0, 0, 1, 0, 2 * PI}, false, false, false},
    {"full-clockwise", ARC, false, 0, 0, {0, 0, 1, 0, 2 * PI}, true, false, false},
    {"two-turns", ARC, false, 0, 0, {0, 0, 1, 0, 4 * PI}, false, false, false},
    {"two-turns-clockwise", ARC, false, 0, 0, {0, 0, 1, 0, 4 * PI}, true, false, false},
    {"over-full", ARC, false, 0, 0, {0, 0, 1, 0, 2 * PI + 1}, false, false, false},
    {"to-minus-quarter", ARC, false, 0, 0, {0, 0, 1, 0, -PI / 2}, false, false, false},
    {"to-minus-quarter-clockwise", ARC, false, 0, 0, {0, 0, 1, 0, -PI / 2}, true, false, false},
    {"to-minus-full", ARC, false, 0, 0, {0, 0, 1, 0, -2 * PI}, false, false, false},
    {"to-minus-full-clockwise", ARC, false, 0, 0, {0, 0, 1, 0, -2 * PI}, true, false, false},
    {"start-equals-end", ARC, false, 0, 0, {0, 0, 1, 1, 1}, false, false, false},
    {"start-equals-end-clockwise", ARC, false, 0, 0, {0, 0, 1, 1, 1}, true, false, false},
    {"quarter-to-0", ARC, false, 0, 0, {0, 0, 1, PI / 2, 0}, false, false, false},
    {"quarter-to-0-clockwise", ARC, false, 0, 0, {0, 0, 1, PI / 2, 0}, true, false, false},
    {"tiny-sweep", ARC, false, 0, 0, {0, 0, 1, 0, 1e-9}, false, false, false},
    {"tiny-sweep-clockwise", ARC, false, 0, 0, {0, 0, 1, 0, 1e-9}, true, false, false},
    {"large-angles", ARC, false, 0, 0, {0, 0, 1, 100, 101}, false, false, false},
    {"radius-0", ARC, false, 0, 0, {3, 4, 0, 0, PI / 2}, false, true, false},
    {"radius-negative", ARC, false, 0, 0, {0, 0, -1, 0, PI / 2}, false, true, false},
    {"nan-start", ARC, false, 0, 0, {0, 0, 1, NAN, PI / 2}, false, true, false},
    {"nan-end", ARC, false, 0, 0, {0, 0, 1, 0, NAN}, false, true, false},
    {"inf-end", ARC, false, 0, 0, {0, 0, 1, 0, INFINITY}, false, true, false},
    {"nan-radius", ARC, false, 0, 0, {0, 0, NAN, 0, PI / 2}, false, true, false},
    {"after-move-elsewhere", ARC, true, 5, 5, {0, 0, 1, 0, PI / 2}, false, false, true},
    {"after-move-at-start", ARC, true, 1, 0, {0, 0, 1, 0, PI / 2}, false, false, false},
    {"after-move-radius-0", ARC, true, 5, 5, {3, 4, 0, 0, PI / 2}, false, true, false},
    {"relative-quarter", RELATIVE, false, 0, 0, {0, 0, 1, 0, PI / 2}, false, false, true},
    {"relative-minus-quarter", RELATIVE, false, 0, 0, {0, 0, 1, 0, -PI / 2}, false, false, false},
    {"relative-full", RELATIVE, false, 0, 0, {0, 0, 1, 0, 2 * PI}, false, false, false},
    {"relative-minus-full", RELATIVE, false, 0, 0, {0, 0, 1, 0, -2 * PI}, false, false, false},
    {"relative-3pi", RELATIVE, false, 0, 0, {0, 0, 1, 0, 3 * PI}, false, false, false},
    {"relative-0", RELATIVE, false, 0, 0, {0, 0, 1, 0, 0}, false, false, false},
    {"relative-start-pi/4", RELATIVE, false, 0, 0, {0, 0, 1, PI / 4, PI / 2}, false, false, false},
    {"relative-after-move", RELATIVE, true, 5, 5, {0, 0, 1, 0, PI / 2}, false, false, false},
    {"relative-nan-delta", RELATIVE, false, 0, 0, {0, 0, 1, 0, NAN}, false, true, false},
    {"to-point-right-angle", TO_POINT, true, 0, 0, {10, 0, 10, 10, 1}, false, false, true},
    {"to-point-right-angle-other-way",
     TO_POINT,
     true,
     0,
     0,
     {10, 0, 10, -10, 1},
     false,
     false,
     false},
    {"to-point-start-on-tangent", TO_POINT, true, 9, 0, {10, 0, 10, 10, 1}, false, false, false},
    {"to-point-acute", TO_POINT, true, 0, 0, {10, 0, 0, 5, 1}, false, false, false},
    {"to-point-collinear", TO_POINT, true, 0, 0, {5, 0, 10, 0, 1}, false, false, false},
    {"to-point-collinear-back", TO_POINT, true, 0, 0, {10, 0, 5, 0, 1}, false, false, false},
    {"to-point-radius-0", TO_POINT, true, 0, 0, {10, 0, 10, 10, 0}, false, false, false},
    {"to-point-radius-negative", TO_POINT, true, 0, 0, {10, 0, 10, 10, -1}, false, true, false},
    {"to-point-radius-too-large", TO_POINT, true, 0, 0, {10, 0, 10, 10, 100}, false, false, false},
    {"to-point-p1-equals-p2", TO_POINT, true, 0, 0, {10, 0, 10, 0, 1}, false, false, false},
    {"to-point-current-equals-p1", TO_POINT, true, 0, 0, {0, 0, 10, 10, 1}, false, false, false},
    {"to-point-all-equal", TO_POINT, true, 3, 3, {3, 3, 3, 3, 1}, false, false, false},
    {"to-point-no-current", TO_POINT, false, 0, 0, {10, 0, 10, 10, 1}, false, true, false},
    {"to-point-nan-radius", TO_POINT, true, 0, 0, {10, 0, 10, 10, NAN}, false, true, false},
};

static const struct arc_case *arc_now;

static void b_arc(void)
{
    const double *v = arc_now->v;

    if (arc_now->pre)
        mv(arc_now->px, arc_now->py);
    switch (arc_now->kind) {
    case ARC:
        CGPathAddArc(P, M, v[0], v[1], v[2], v[3], v[4], arc_now->clockwise);
        break;
    case RELATIVE:
        CGPathAddRelativeArc(P, M, v[0], v[1], v[2], v[3], v[4]);
        break;
    default:
        CGPathAddArcToPoint(P, M, v[0], v[1], v[2], v[3], v[4]);
        break;
    }
}

static void check_arc(void)
{
    for (size_t i = 0; i < COUNT(arc_cases); i++) {
        arc_now = &arc_cases[i];
        run("arc", arc_now->name, b_arc, arc_now->child);
    }
}

// ---- transform

static void b_add_path(void)
{
    CGPathRef other;
    const CGAffineTransform *saved = M;

    M = NULL;
    other = CGPathCreateWithRect(R(1, 2, 3, 4), NULL);
    mv(7, 8);
    ln(9, 9);
    M = saved;
    CGPathAddPath(P, M, other);
    CGPathRelease(other);
}

static void b_add_open_path(void)
{
    CGMutablePathRef target = P, other;
    const CGAffineTransform *saved = M;

    M = NULL;
    other = make(b_quad);
    P = target;
    mv(7, 8);
    ln(9, 9);
    M = saved;
    CGPathAddPath(P, M, other);
    CGPathRelease(other);
}

static void b_add_empty_path(void)
{
    CGMutablePathRef target = P, other;

    other = make(b_empty);
    P = target;
    mv(7, 8);
    CGPathAddPath(P, M, other);
    CGPathRelease(other);
}

static void b_add_path_to_itself(void)
{
    mv(1, 2);
    ln(3, 4);
    CGPathAddPath(P, M, P);
}

static void check_transform(void)
{
    const CGAffineTransform rotation = {0, 1, -1, 0, 0, 0};
    const CGAffineTransform singular = {0, 0, 0, 0, 5, 6};
    CGMutablePathRef source, mutable_copy;
    CGPathRef copy;

    M = &scale_and_move;
    for (size_t i = 0; i < COUNT(build_cases); i++) {
        if (build_cases[i].transformed)
            run("transform", build_cases[i].name, build_cases[i].build, build_cases[i].child);
    }
    for (size_t i = 0; i < COUNT(arc_cases); i++) {
        if (arc_cases[i].transformed) {
            arc_now = &arc_cases[i];
            run("transform", arc_now->name, b_arc, arc_now->child);
        }
    }
    run("transform", "add-path", b_add_path, false);
    run("transform", "add-open-path", b_add_open_path, false);
    create("transform", "create-rect", 0, R(10, 20, 30, 40), 0, 0, false);
    create("transform", "create-ellipse", 1, R(0, 0, 20, 10), 0, 0, false);
    create("transform", "create-rounded-small", 2, R(0, 0, 20, 10), 2, 1, false);
    M = &rotation;
    run("transform", "rect-quarter-turn", b_rect, false);
    run("transform", "ellipse-quarter-turn", b_ellipse, false);
    create("transform", "create-rect-quarter-turn", 0, R(10, 20, 30, 40), 0, 0, false);
    M = NULL;
    run("transform", "add-path-null-transform", b_add_path, false);
    run("transform", "add-open-path-null-transform", b_add_open_path, false);
    run("transform", "add-empty-path", b_add_empty_path, false);
    run("transform", "add-path-to-itself", b_add_path_to_itself, true);

    source = make(b_close_line);
    copy = CGPathCreateCopyByTransformingPath(source, &scale_and_move);
    dump("transform", "copy-by-transforming", copy);
    CGPathRelease(copy);
    copy = CGPathCreateCopyByTransformingPath(source, NULL);
    dump("transform", "copy-by-transforming-null", copy);
    CGPathRelease(copy);
    copy = CGPathCreateCopyByTransformingPath(source, &singular);
    dump("transform", "copy-by-transforming-singular", copy);
    CGPathRelease(copy);
    mutable_copy = CGPathCreateMutableCopyByTransformingPath(source, &scale_and_move);
    dump("transform", "mutable-copy-by-transforming", mutable_copy);
    if (mutable_copy != NULL) {
        // Is what is added afterwards transformed as well?
        CGPathAddLineToPoint(mutable_copy, NULL, 1, 1);
        dump("transform", "mutable-copy-by-transforming-then-line", mutable_copy);
    }
    CGPathRelease(mutable_copy);
    mutable_copy = CGPathCreateMutableCopyByTransformingPath(source, NULL);
    dump("transform", "mutable-copy-by-transforming-null", mutable_copy);
    CGPathRelease(mutable_copy);
    CGPathRelease(source);

    source = make(b_rect);
    copy = CGPathCreateCopyByTransformingPath(source, &scale_and_move);
    dump("transform", "copy-by-transforming-rect", copy);
    CGPathRelease(copy);
    copy = CGPathCreateCopyByTransformingPath(source, &rotation);
    dump("transform", "copy-by-transforming-rect-quarter-turn", copy);
    CGPathRelease(copy);
    CGPathRelease(source);
}

// ---- box

static void b_cubic_outside(void)
{
    mv(0, 0);
    cv(0, 100, 100, 100, 100, 0);
}

static void b_cubic_loop(void)
{
    mv(0, 0);
    cv(150, 100, -50, 100, 100, 0);
}

static void b_quad_outside(void)
{
    mv(0, 0);
    qd(50, 100, 100, 0);
}

static void b_horizontal_line(void)
{
    mv(1, 5);
    ln(9, 5);
}

static void b_trailing_move(void)
{
    rc(0, 0, 10, 10);
    mv(1000, 2000);
}

static void b_leading_move(void)
{
    mv(1000, 2000);
    mv(0, 0);
    ln(10, 10);
}

static void b_middle_move(void)
{
    mv(0, 0);
    ln(10, 10);
    mv(1000, 2000);
    mv(20, 20);
    ln(30, 30);
}

static void b_degenerate_closed(void)
{
    mv(5, 5);
    ln(5, 5);
    cl();
}

static void b_trailing_point_subpath(void)
{
    rc(0, 0, 10, 10);
    mv(1000, 2000);
    cl();
}

static void b_circle(void)
{
    CGPathAddEllipseInRect(P, M, R(-1, -1, 2, 2));
}

static const struct build_case box_cases[] = {
    {"empty", b_empty, false, false},
    {"move", b_move, false, false},
    {"move-move", b_move_move, false, false},
    {"move-close", b_move_close, false, false},
    {"horizontal-line", b_horizontal_line, false, false},
    {"cubic-outside", b_cubic_outside, false, false},
    {"cubic-loop", b_cubic_loop, false, false},
    {"quad-outside", b_quad_outside, false, false},
    {"circle", b_circle, false, false},
    {"trailing-move", b_trailing_move, false, false},
    {"leading-move", b_leading_move, false, false},
    {"middle-move", b_middle_move, false, false},
    {"degenerate-closed", b_degenerate_closed, false, false},
    {"trailing-point-subpath", b_trailing_point_subpath, false, false},
};

// ---- is-rect

static void b_four_lines_closed(void)
{
    mv(10, 20);
    ln(40, 20);
    ln(40, 60);
    ln(10, 60);
    cl();
}

static void b_four_lines_open(void)
{
    mv(10, 20);
    ln(40, 20);
    ln(40, 60);
    ln(10, 60);
}

static void b_four_lines_back(void)
{
    mv(10, 20);
    ln(40, 20);
    ln(40, 60);
    ln(10, 60);
    ln(10, 20);
}

static void b_four_lines_back_closed(void)
{
    mv(10, 20);
    ln(40, 20);
    ln(40, 60);
    ln(10, 60);
    ln(10, 20);
    cl();
}

static void b_other_direction(void)
{
    mv(10, 20);
    ln(10, 60);
    ln(40, 60);
    ln(40, 20);
    cl();
}

static void b_other_corner(void)
{
    mv(40, 60);
    ln(10, 60);
    ln(10, 20);
    ln(40, 20);
    cl();
}

static void b_diamond(void)
{
    mv(10, 0);
    ln(20, 10);
    ln(10, 20);
    ln(0, 10);
    cl();
}

static void b_parallelogram(void)
{
    mv(0, 0);
    ln(10, 0);
    ln(15, 10);
    ln(5, 10);
    cl();
}

static void b_extra_point_on_edge(void)
{
    mv(10, 20);
    ln(25, 20);
    ln(40, 20);
    ln(40, 60);
    ln(10, 60);
    cl();
}

static void b_rect_move(void)
{
    rc(10, 20, 30, 40);
    mv(0, 0);
}

static void b_move_rect(void)
{
    mv(0, 0);
    rc(10, 20, 30, 40);
}

static void b_two_rects(void)
{
    rc(10, 20, 30, 40);
    rc(10, 20, 30, 40);
}

static void b_rect_close(void)
{
    rc(10, 20, 30, 40);
    cl();
}

static const struct build_case is_rect_cases[] = {
    {"add-rect", b_rect, false, false},
    {"add-rect-negative", b_rect_negative, false, false},
    {"add-rect-negative-width", b_rect_negative_width, false, false},
    {"add-rect-zero", b_rect_zero, false, false},
    {"add-rect-zero-width", b_rect_zero_width, false, false},
    {"four-lines-closed", b_four_lines_closed, false, false},
    {"four-lines-open", b_four_lines_open, false, false},
    {"four-lines-back", b_four_lines_back, false, false},
    {"four-lines-back-closed", b_four_lines_back_closed, false, false},
    {"other-direction", b_other_direction, false, false},
    {"other-corner", b_other_corner, false, false},
    {"diamond", b_diamond, false, false},
    {"parallelogram", b_parallelogram, false, false},
    {"extra-point-on-edge", b_extra_point_on_edge, false, false},
    {"rect-move", b_rect_move, false, false},
    {"move-rect", b_move_rect, false, false},
    {"two-rects", b_two_rects, false, false},
    {"rect-close", b_rect_close, false, false},
    {"rounded-0", b_rounded_0, false, false},
    {"empty", b_empty, false, false},
};

static void null_out(void)
{
    CGPathRef path = CGPathCreateWithRect(R(10, 20, 30, 40), NULL);
    probe_note("is-rect", "case=null-out result=%d", (int)CGPathIsRect(path, NULL));
    CGPathRelease(path);
}

static void check_is_rect(void)
{
    const CGAffineTransform rotation = {0, 1, -1, 0, 0, 0};

    run_all("is-rect", is_rect_cases, COUNT(is_rect_cases));
    create("is-rect", "create-rect", 0, R(10, 20, 30, 40), 0, 0, false);
    create("is-rect", "create-rect-negative", 0, R(40, 60, -30, -40), 0, 0, false);
    M = &scale_and_move;
    create("is-rect", "create-rect-scaled", 0, R(10, 20, 30, 40), 0, 0, false);
    M = &rotation;
    create("is-rect", "create-rect-quarter-turn", 0, R(10, 20, 30, 40), 0, 0, false);
    run("is-rect", "add-rect-quarter-turn", b_rect, false);
    M = NULL;
    cg_child("is-rect", "null-out", null_out);
}

// ---- contains

static void hits(const char *name, CGPathRef path, const CGAffineTransform *m,
                 const double (*points)[2], size_t count)
{
    char a[256];

    for (size_t i = 0; i < count; i++) {
        CGPoint p = {points[i][0], points[i][1]};
        probe_note("contains", "case=%s/%zu point=%s winding=%d evenodd=%d", name, i,
                   cg_point(a, p), (int)CGPathContainsPoint(path, m, p, false),
                   (int)CGPathContainsPoint(path, m, p, true));
    }
}

static void hits_built(const char *name, void (*build)(void), const CGAffineTransform *m,
                       const double (*points)[2], size_t count)
{
    CGMutablePathRef path = make(build);

    hits(name, path, m, points, count);
    CGPathRelease(path);
}

static void b_unit_square(void)
{
    mv(0, 0);
    ln(1, 0);
    ln(1, 1);
    ln(0, 1);
    cl();
}

static void b_unit_square_clockwise(void)
{
    mv(0, 0);
    ln(0, 1);
    ln(1, 1);
    ln(1, 0);
    cl();
}

static void b_unit_square_rect(void)
{
    rc(0, 0, 1, 1);
}

static void b_unit_square_open(void)
{
    mv(0, 0);
    ln(1, 0);
    ln(1, 1);
    ln(0, 1);
}

static void b_open_angle(void)
{
    mv(0, 0);
    ln(10, 0);
    ln(10, 10);
}

static void b_nested_same(void)
{
    rc(0, 0, 10, 10);
    rc(3, 3, 4, 4);
}

static void b_nested_opposite(void)
{
    rc(0, 0, 10, 10);
    mv(3, 3);
    ln(3, 7);
    ln(7, 7);
    ln(7, 3);
    cl();
}

static void b_star(void)
{
    mv(50, 0);
    ln(21, 90);
    ln(98, 35);
    ln(2, 35);
    ln(79, 90);
    cl();
}

static void b_edge_with_vertex(void)
{
    mv(0, 0);
    ln(2, 0);
    ln(4, 0);
    ln(4, 2);
    ln(0, 2);
    cl();
}

static void b_big_diamond(void)
{
    mv(0, 1);
    ln(1, 0);
    ln(2, 1);
    ln(1, 2);
    cl();
}

static void b_touching_squares(void)
{
    rc(0, 0, 1, 1);
    rc(1, 0, 1, 1);
}

static void nan_point(void)
{
    static const double points[][2] = {{NAN, 0.5}, {0.5, NAN}, {INFINITY, 0.5}, {-INFINITY, 0.5}};
    hits_built("square-odd-point", b_unit_square, NULL, points, COUNT(points));
}

static void check_contains(void)
{
    static const double around[][2] = {
        {0, 0},           {1, 0},           {1, 1},           {0, 1},       {0.5, 0},
        {1, 0.5},         {0.5, 1},         {0, 0.5},         {0.5, 0.5},   {-1e-12, 0.5},
        {1 + 1e-12, 0.5}, {0.5, -1e-12},    {0.5, 1 + 1e-12}, {1e-12, 0.5}, {1 - 1e-12, 0.5},
        {0.5, 1e-12},     {0.5, 1 - 1e-12}, {-1, 0.5},        {2, 0.5},     {-1, 0},
        {-1, 1},          {2, 0},           {2, 1},
    };
    static const double angle[][2] = {{9, 1}, {5, 4}, {5, 5}, {5, 6}, {1, 9}, {10, 5}, {5, 0}};
    static const double nested[][2] = {{5, 5}, {1, 5}, {3, 5}, {7, 5}, {11, 5}};
    static const double star[][2] = {{50, 50}, {50, 10}, {30, 40}, {50, 34}, {50, 35}, {10, 80}};
    static const double vertex[][2] = {{2, 0}, {1, 0}, {3, 0}, {2, 1}, {-1, 0}, {5, 0}, {2, 2}};
    static const double diamond[][2] = {{1, 1}, {-1, 1}, {3, 1},     {0.5, 1},   {1, 0},  {1, 2},
                                        {0, 1}, {2, 1},  {0.5, 0.5}, {1.5, 1.5}, {-1, 0}, {-1, 2}};
    static const double shared[][2] = {{1, 0.5}, {1, 0}, {1, 1}, {0.5, 0.5}, {1.5, 0.5}};
    static const double moved[][2] = {
        {0.5, 0.5}, {101, 201.5}, {-49.75, -66.5}, {100, 200}, {102, 203}};
    static const double circle[][2] = {
        {0, 0},           {0.999999, 0},      {1.000001, 0}, {1, 0}, {0.7071, 0.7071},
        {0.7072, 0.7072}, {0.70715, 0.70715}, {-1, 0},       {0, 1}, {0, -1}};

    hits_built("square", b_unit_square, NULL, around, COUNT(around));
    hits_built("square-clockwise", b_unit_square_clockwise, NULL, around, COUNT(around));
    hits_built("square-add-rect", b_unit_square_rect, NULL, around, COUNT(around));
    hits_built("square-open", b_unit_square_open, NULL, around, COUNT(around));
    hits_built("open-angle", b_open_angle, NULL, angle, COUNT(angle));
    hits_built("nested-same", b_nested_same, NULL, nested, COUNT(nested));
    hits_built("nested-opposite", b_nested_opposite, NULL, nested, COUNT(nested));
    hits_built("star", b_star, NULL, star, COUNT(star));
    hits_built("edge-with-vertex", b_edge_with_vertex, NULL, vertex, COUNT(vertex));
    hits_built("diamond", b_big_diamond, NULL, diamond, COUNT(diamond));
    hits_built("touching-squares", b_touching_squares, NULL, shared, COUNT(shared));
    hits_built("circle", b_circle, NULL, circle, COUNT(circle));
    hits_built("square-with-transform", b_unit_square, &scale_and_move, moved, COUNT(moved));
    hits_built("square-identity-transform", b_unit_square, &CGAffineTransformIdentity, moved, 2);
    hits_built("empty", b_empty, NULL, around, 1);
    hits_built("move-only", b_move, NULL, (const double[][2]){{1, 2}, {0, 0}}, 2);
    hits_built("line-only", b_horizontal_line, NULL, (const double[][2]){{5, 5}, {1, 5}, {5, 6}},
               3);
    cg_child("contains", "square-odd-point", nan_point);
}

// ---- equal

static void b_unit_square_ulp(void)
{
    mv(0, 0);
    ln(1, 0);
    ln(1, nextafter(1, 2));
    ln(0, 1);
    cl();
}

static void b_unit_square_negzero(void)
{
    mv(-0.0, -0.0);
    ln(1, 0);
    ln(1, 1);
    ln(0, 1);
    cl();
}

static void b_unit_square_move(void)
{
    b_unit_square();
    mv(5, 5);
}

static void b_unit_square_back(void)
{
    mv(0, 0);
    ln(1, 0);
    ln(1, 1);
    ln(0, 1);
    ln(0, 0);
    cl();
}

static void b_quad_as_cubic(void)
{
    mv(0, 0);
    cv(10.0 / 3, 20.0 / 3, 20.0 / 3, 20.0 / 3, 10, 0);
}

static void equal(const char *name, void (*one)(void), void (*two)(void))
{
    CGMutablePathRef a = make(one), b = make(two);

    probe_note("equal", "case=%s equal=%d reversed=%d", name, (int)CGPathEqualToPath(a, b),
               (int)CGPathEqualToPath(b, a));
    CGPathRelease(a);
    CGPathRelease(b);
}

static void check_equal(void)
{
    CGMutablePathRef source = make(b_close_line), mutable_copy;
    CGPathRef copy, transformed, rect;

    equal("same-sequence", b_close_line, b_close_line);
    equal("empty-empty", b_empty, b_empty);
    equal("empty-move", b_empty, b_move);
    equal("add-rect-vs-four-lines", b_unit_square_rect, b_unit_square);
    equal("four-lines-vs-clockwise", b_unit_square, b_unit_square_clockwise);
    equal("closed-vs-open", b_unit_square, b_unit_square_open);
    equal("closed-vs-line-back-and-close", b_unit_square, b_unit_square_back);
    equal("one-ulp", b_unit_square, b_unit_square_ulp);
    equal("negative-zero", b_unit_square, b_unit_square_negzero);
    equal("trailing-move", b_unit_square, b_unit_square_move);
    equal("move-vs-move-move", b_move, b_move_move);
    equal("quad-vs-same-cubic", b_quad, b_quad_as_cubic);
    equal("close-vs-close-close", b_close_line, b_close_close);

    probe_note("equal", "case=itself equal=%d", (int)CGPathEqualToPath(source, source));
    copy = CGPathCreateCopy(source);
    probe_note("equal", "case=mutable-vs-immutable-copy equal=%d",
               (int)CGPathEqualToPath(source, copy));
    mutable_copy = CGPathCreateMutableCopy(source);
    probe_note("equal", "case=mutable-vs-mutable-copy equal=%d",
               (int)CGPathEqualToPath(source, mutable_copy));
    transformed = CGPathCreateCopyByTransformingPath(source, &CGAffineTransformIdentity);
    probe_note("equal", "case=vs-identity-transformed-copy equal=%d",
               (int)CGPathEqualToPath(source, transformed));
    CGPathRelease(transformed);
    CGPathRelease(copy);
    CGPathRelease(mutable_copy);
    CGPathRelease(source);

    source = make(b_unit_square_rect);
    rect = CGPathCreateWithRect(R(0, 0, 1, 1), NULL);
    probe_note("equal", "case=add-rect-vs-create-with-rect equal=%d",
               (int)CGPathEqualToPath(source, rect));
    CGPathRelease(source);
    source = make(b_unit_square);
    probe_note("equal", "case=four-lines-vs-create-with-rect equal=%d",
               (int)CGPathEqualToPath(source, rect));
    CGPathRelease(source);
    CGPathRelease(rect);
}

// ---- copy

static void check_copy(void)
{
    CGPathRef immutable = CGPathCreateWithRect(R(10, 20, 30, 40), NULL);
    CGMutablePathRef mutable = make(b_lines), mutable_copy;
    CGPathRef copy, again;

    copy = CGPathCreateCopy(immutable);
    probe_note("copy", "case=copy-of-immutable pointer=%s equal=%d",
               copy == immutable ? "same" : "different", (int)CGPathEqualToPath(copy, immutable));
    CGPathRelease(copy);

    copy = CGPathCreateCopy(mutable);
    probe_note("copy", "case=copy-of-mutable pointer=%s equal=%d",
               copy == (CGPathRef) mutable ? "same" : "different",
               (int)CGPathEqualToPath(copy, mutable));
    again = CGPathCreateCopy(copy);
    probe_note("copy", "case=copy-of-copy pointer=%s", again == copy ? "same" : "different");
    CGPathRelease(again);
    // Does the copy change when the mutable original does?
    CGPathAddLineToPoint(mutable, NULL, 77, 88);
    dump("copy", "copy-after-original-changed", copy);
    dump("copy", "original-after-change", mutable);
    CGPathRelease(copy);

    mutable_copy = CGPathCreateMutableCopy(mutable);
    probe_note("copy", "case=mutable-copy-of-mutable pointer=%s",
               mutable_copy == mutable ? "same" : "different");
    CGPathCloseSubpath(mutable_copy);
    CGPathAddLineToPoint(mutable_copy, NULL, 55, 66);
    dump("copy", "mutable-copy-after-change", mutable_copy);
    dump("copy", "original-after-copy-changed", mutable);
    CGPathRelease(mutable_copy);

    mutable_copy = CGPathCreateMutableCopy(immutable);
    CGPathAddLineToPoint(mutable_copy, NULL, 55, 66);
    dump("copy", "mutable-copy-of-immutable-after-change", mutable_copy);
    dump("copy", "immutable-after-copy-changed", immutable);
    CGPathRelease(mutable_copy);

    CGPathRelease(mutable);
    CGPathRelease(immutable);
}

// ---- dash

static void b_line_10(void)
{
    mv(0, 0);
    ln(10, 0);
}

static void b_square_10(void)
{
    mv(0, 0);
    ln(10, 0);
    ln(10, 10);
    ln(0, 10);
    cl();
}

static void b_two_lines(void)
{
    mv(0, 0);
    ln(10, 0);
    mv(0, 5);
    ln(10, 5);
}

static void b_line_close(void)
{
    mv(0, 0);
    ln(10, 0);
    cl();
}

struct dash_case {
    const char *name;
    void (*build)(void);
    bool transformed;
    double phase;
    double lengths[4];
    size_t count;
    bool no_lengths; // pass NULL
    long head;
    bool child;
};

static const struct dash_case dash_cases[] = {
    {"line-2-1-phase-0", b_line_10, false, 0, {2, 1}, 2, false, LONG_MAX, false},
    {"line-2-1-phase-0.5", b_line_10, false, 0.5, {2, 1}, 2, false, LONG_MAX, false},
    {"line-2-1-phase-1", b_line_10, false, 1, {2, 1}, 2, false, LONG_MAX, false},
    {"line-2-1-phase-2", b_line_10, false, 2, {2, 1}, 2, false, LONG_MAX, false},
    {"line-2-1-phase-2.5", b_line_10, false, 2.5, {2, 1}, 2, false, LONG_MAX, false},
    {"line-2-1-phase-3", b_line_10, false, 3, {2, 1}, 2, false, LONG_MAX, false},
    {"line-2-1-phase--1", b_line_10, false, -1, {2, 1}, 2, false, LONG_MAX, false},
    {"line-2-1-phase--2.5", b_line_10, false, -2.5, {2, 1}, 2, false, LONG_MAX, false},
    {"line-2-1-phase-100", b_line_10, false, 100, {2, 1}, 2, false, LONG_MAX, false},
    {"line-3", b_line_10, false, 0, {3}, 1, false, LONG_MAX, false},
    {"line-2-1-3", b_line_10, false, 0, {2, 1, 3}, 3, false, LONG_MAX, false},
    {"line-5-5", b_line_10, false, 0, {5, 5}, 2, false, LONG_MAX, false},
    {"line-20-5", b_line_10, false, 0, {20, 5}, 2, false, LONG_MAX, false},
    {"line-0-1", b_line_10, false, 0, {0, 1}, 2, false, LONG_MAX, false},
    {"line-1-0", b_line_10, false, 0, {1, 0}, 2, false, LONG_MAX, false},
    {"line-0-0", b_line_10, false, 0, {0, 0}, 2, false, LONG_MAX, true},
    {"line-negative-length", b_line_10, false, 0, {-1, 2}, 2, false, LONG_MAX, true},
    {"line-nan-length", b_line_10, false, 0, {NAN, 2}, 2, false, LONG_MAX, true},
    {"line-nan-phase", b_line_10, false, NAN, {2, 1}, 2, false, LONG_MAX, true},
    {"line-count-0", b_line_10, false, 0, {2, 1}, 0, false, LONG_MAX, true},
    {"line-null-lengths", b_line_10, false, 0, {0}, 0, true, LONG_MAX, true},
    {"square-3-2", b_square_10, false, 0, {3, 2}, 2, false, LONG_MAX, false},
    {"square-7-5", b_square_10, false, 0, {7, 5}, 2, false, LONG_MAX, false},
    {"add-rect-3-2", b_rect, false, 0, {3, 2}, 2, false, LONG_MAX, false},
    {"open-angle-7-5", b_open_angle, false, 0, {7, 5}, 2, false, LONG_MAX, false},
    {"two-lines-4-3", b_two_lines, false, 0, {4, 3}, 2, false, LONG_MAX, false},
    {"line-close-4-3", b_line_close, false, 0, {4, 3}, 2, false, LONG_MAX, false},
    {"move-only-2-1", b_move, false, 0, {2, 1}, 2, false, LONG_MAX, false},
    {"empty-2-1", b_empty, false, 0, {2, 1}, 2, false, LONG_MAX, true},
    {"cubic-1-1", b_cubic, false, 0, {1, 1}, 2, false, 6, false},
    {"quad-4-2", b_quad, false, 0, {4, 2}, 2, false, 12, false},
    {"line-2-1-transform", b_line_10, true, 0, {2, 1}, 2, false, LONG_MAX, false},
    {"square-3-2-transform", b_square_10, true, 0, {3, 2}, 2, false, LONG_MAX, false},
};

static const struct dash_case *dash_now;

static void dash_body(void)
{
    CGMutablePathRef source = make(dash_now->build);
    CGPathRef dashed = CGPathCreateCopyByDashingPath(
        source, dash_now->transformed ? &scale_and_move : NULL, dash_now->phase,
        dash_now->no_lengths ? NULL : dash_now->lengths, dash_now->count);

    dump_some("dash", dash_now->name, dashed, dash_now->head, 0);
    CGPathRelease(dashed);
    CGPathRelease(source);
}

static void check_dash(void)
{
    for (size_t i = 0; i < COUNT(dash_cases); i++) {
        dash_now = &dash_cases[i];
        if (dash_now->child)
            cg_child("dash", dash_now->name, dash_body);
        else
            dash_body();
    }
}

// ---- stroke

static void b_right_turn(void)
{
    mv(0, 0);
    ln(10, 0);
    ln(10, -10);
}

static void b_reversal(void)
{
    mv(0, 0);
    ln(10, 0);
    ln(0, 0);
}

static void b_straight_through(void)
{
    mv(0, 0);
    ln(5, 0);
    ln(10, 0);
}

static void b_point_close(void)
{
    mv(5, 5);
    cl();
}

static void b_point_line(void)
{
    mv(5, 5);
    ln(5, 5);
}

static void b_point_move(void)
{
    mv(5, 5);
}

struct stroke_case {
    const char *name;
    void (*build)(void);
    bool transformed;
    double width;
    CGLineCap cap;
    CGLineJoin join;
    double miter;
    bool child;
};

static const struct stroke_case stroke_cases[] = {
    {"line-butt", b_line_10, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"line-round", b_line_10, false, 2, kCGLineCapRound, kCGLineJoinMiter, 10, false},
    {"line-square", b_line_10, false, 2, kCGLineCapSquare, kCGLineJoinMiter, 10, false},
    {"angle-miter", b_open_angle, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"angle-round", b_open_angle, false, 2, kCGLineCapButt, kCGLineJoinRound, 10, false},
    {"angle-bevel", b_open_angle, false, 2, kCGLineCapButt, kCGLineJoinBevel, 10, false},
    {"angle-miter-limit-1", b_open_angle, false, 2, kCGLineCapButt, kCGLineJoinMiter, 1, false},
    {"angle-miter-limit-1.4142", b_open_angle, false, 2, kCGLineCapButt, kCGLineJoinMiter, 1.4142,
     false},
    {"angle-miter-limit-1.4143", b_open_angle, false, 2, kCGLineCapButt, kCGLineJoinMiter, 1.4143,
     false},
    {"angle-miter-limit-0", b_open_angle, false, 2, kCGLineCapButt, kCGLineJoinMiter, 0, true},
    {"right-turn-miter", b_right_turn, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"reversal-miter", b_reversal, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"reversal-round", b_reversal, false, 2, kCGLineCapButt, kCGLineJoinRound, 10, false},
    {"straight-through-miter", b_straight_through, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10,
     false},
    {"square-miter", b_square_10, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"square-bevel", b_square_10, false, 2, kCGLineCapButt, kCGLineJoinBevel, 10, false},
    {"add-rect-miter", b_rect, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"point-close-butt", b_point_close, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"point-close-round", b_point_close, false, 2, kCGLineCapRound, kCGLineJoinMiter, 10, false},
    {"point-close-square", b_point_close, false, 2, kCGLineCapSquare, kCGLineJoinMiter, 10, false},
    {"point-line-butt", b_point_line, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"point-line-round", b_point_line, false, 2, kCGLineCapRound, kCGLineJoinMiter, 10, false},
    {"point-line-square", b_point_line, false, 2, kCGLineCapSquare, kCGLineJoinMiter, 10, false},
    {"point-move-butt", b_point_move, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"point-move-round", b_point_move, false, 2, kCGLineCapRound, kCGLineJoinMiter, 10, false},
    {"point-move-square", b_point_move, false, 2, kCGLineCapSquare, kCGLineJoinMiter, 10, false},
    {"empty", b_empty, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, true},
    {"line-width-0", b_line_10, false, 0, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"line-width-0-round", b_line_10, false, 0, kCGLineCapRound, kCGLineJoinMiter, 10, false},
    {"line-width-negative", b_line_10, false, -2, kCGLineCapButt, kCGLineJoinMiter, 10, true},
    {"line-width-nan", b_line_10, false, NAN, kCGLineCapButt, kCGLineJoinMiter, 10, true},
    {"line-width-1", b_line_10, false, 1, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"two-lines-butt", b_two_lines, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"quad-butt", b_quad, false, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"line-butt-transform", b_line_10, true, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
    {"line-round-transform", b_line_10, true, 2, kCGLineCapRound, kCGLineJoinMiter, 10, false},
    {"angle-miter-transform", b_open_angle, true, 2, kCGLineCapButt, kCGLineJoinMiter, 10, false},
};

static const struct stroke_case *stroke_now;

static void stroke_body(void)
{
    CGMutablePathRef source = make(stroke_now->build);
    CGPathRef stroked = CGPathCreateCopyByStrokingPath(
        source, stroke_now->transformed ? &scale_and_move : NULL, stroke_now->width,
        stroke_now->cap, stroke_now->join, stroke_now->miter);

    dump_some("stroke", stroke_now->name, stroked, 60, 0);
    CGPathRelease(stroked);
    CGPathRelease(source);
}

static void check_stroke(void)
{
    for (size_t i = 0; i < COUNT(stroke_cases); i++) {
        stroke_now = &stroke_cases[i];
        if (stroke_now->child)
            cg_child("stroke", stroke_now->name, stroke_body);
        else
            stroke_body();
    }
}

// ---- flatten

static void b_quarter_100(void)
{
    CGPathAddArc(P, M, 0, 0, 100, 0, PI / 2, false);
}

static void b_cubic_100(void)
{
    mv(0, 0);
    cv(0, 100, 100, 100, 100, 0);
}

static void b_quad_100(void)
{
    mv(0, 0);
    qd(50, 100, 100, 0);
    cl();
}

// How far the vertices of a flattened quarter circle of radius 100 about the origin lie
// outside and inside the true circle, and how far the middle of the longest-sagging
// chord lies inside it.
struct measure {
    double outside, inside, sag;
    CGPoint last;
    bool has_last;
};

static void measure_visit(void *info, const CGPathElement *element)
{
    struct measure *measure = info;
    CGPoint p;
    double d;

    if (element->type != kCGPathElementMoveToPoint && element->type != kCGPathElementAddLineToPoint)
        return;
    p = element->points[0];
    d = hypot(p.x, p.y) - 100;
    if (d > measure->outside)
        measure->outside = d;
    if (-d > measure->inside)
        measure->inside = -d;
    if (element->type == kCGPathElementAddLineToPoint && measure->has_last) {
        double sag = 100 - hypot((p.x + measure->last.x) / 2, (p.y + measure->last.y) / 2);
        if (sag > measure->sag)
            measure->sag = sag;
    }
    measure->last = p;
    measure->has_last = true;
}

static const char *flatten_name;
static void (*flatten_build)(void);
static double flatten_threshold;
static bool flatten_measure;

static void flatten_body(void)
{
    if (__builtin_available(macOS 13.0, *)) {
        CGMutablePathRef source = make(flatten_build);
        CGPathRef flat = CGPathCreateCopyByFlattening(source, flatten_threshold);

        dump_some("flatten", flatten_name, flat, 3, 3);
        if (flat != NULL && flatten_measure) {
            struct measure measure = {0, 0, 0, {0, 0}, false};
            char a[32], b[32], c[32];
            CGPathApply(flat, &measure, measure_visit);
            probe_note("flatten",
                       "case=%s vertex-outside-by=%s vertex-inside-by=%s chord-middle-inside-by=%s",
                       flatten_name, cg_num(a, measure.outside), cg_num(b, measure.inside),
                       cg_num(c, measure.sag));
        }
        CGPathRelease(flat);
        CGPathRelease(source);
    }
    else {
        probe_note("flatten", "case=%s unavailable", flatten_name);
    }
}

static void check_flatten(void)
{
    static const struct {
        const char *name;
        double threshold;
        bool child;
    } thresholds[] = {
        {"0.01", 0.01, false}, {"0.1", 0.1, false}, {"0.5", 0.5, false},
        {"1", 1, false},       {"10", 10, false},   {"1000", 1000, false},
        {"0", 0, true},        {"-1", -1, true},    {"nan", NAN, true},
    };
    static const struct {
        const char *name;
        void (*build)(void);
        bool measure;
    } shapes[] = {
        {"quarter-circle", b_quarter_100, true},
        {"cubic", b_cubic_100, false},
        {"quad-closed", b_quad_100, false},
        {"lines-only", b_close_line, false},
    };
    char name[64];

    for (size_t s = 0; s < COUNT(shapes); s++) {
        for (size_t t = 0; t < COUNT(thresholds); t++) {
            // The shapes after the first two are asked at three thresholds only.
            if (s >= 2 && t != 1 && t != 3 && t != 4)
                continue;
            snprintf(name, sizeof(name), "%s/%s", shapes[s].name, thresholds[t].name);
            flatten_name = name;
            flatten_build = shapes[s].build;
            flatten_threshold = thresholds[t].threshold;
            flatten_measure = shapes[s].measure;
            if (thresholds[t].child)
                cg_child("flatten", name, flatten_body);
            else
                flatten_body();
        }
    }
}

// ---- nan

static void b_move_nan(void)
{
    mv(NAN, 0);
}

static void b_move_inf(void)
{
    mv(INFINITY, -INFINITY);
}

static void b_line_nan(void)
{
    mv(0, 0);
    ln(1, NAN);
    ln(2, 2);
}

static void b_line_inf(void)
{
    mv(0, 0);
    ln(INFINITY, 1);
    ln(2, 2);
}

static void b_rect_nan(void)
{
    rc(NAN, 20, 30, 40);
}

static void b_rect_nan_width(void)
{
    rc(10, 20, NAN, 40);
}

static void b_rect_inf_width(void)
{
    rc(10, 20, INFINITY, 40);
}

static void b_curve_nan(void)
{
    mv(0, 0);
    cv(0, 10, NAN, 10, 10, 0);
}

static void b_curve_inf(void)
{
    mv(0, 0);
    cv(0, INFINITY, 10, 10, 10, 0);
}

static void b_quad_nan(void)
{
    mv(0, 0);
    qd(NAN, 10, 10, 0);
}

static void b_ellipse_nan(void)
{
    CGPathAddEllipseInRect(P, M, R(0, 0, NAN, 10));
}

static void b_huge(void)
{
    mv(-1e308, -1e308);
    ln(1e308, 1e308);
}

static const struct build_case nan_cases[] = {
    {"move-nan", b_move_nan, true, false},
    {"move-inf", b_move_inf, true, false},
    {"line-nan", b_line_nan, true, false},
    {"line-inf", b_line_inf, true, false},
    {"rect-nan-x", b_rect_nan, true, false},
    {"rect-nan-width", b_rect_nan_width, true, false},
    {"rect-inf-width", b_rect_inf_width, true, false},
    {"curve-nan", b_curve_nan, true, false},
    {"curve-inf", b_curve_inf, true, false},
    {"quad-nan", b_quad_nan, true, false},
    {"ellipse-nan-width", b_ellipse_nan, true, false},
    {"huge", b_huge, true, false},
};

static void nan_transform(void)
{
    static const CGAffineTransform odd = {NAN, 0, 0, 1, 0, 0};
    M = &odd;
    run_body();
}

// ---- current

static void b_line_then_move_close(void)
{
    mv(1, 2);
    ln(5, 6);
    mv(7, 8);
    cl();
}

static void b_two_subpaths_close(void)
{
    mv(1, 2);
    ln(5, 6);
    cl();
    mv(7, 8);
    ln(9, 9);
    cl();
}

static void check_current(void)
{
    static const struct build_case cases[] = {
        {"empty", b_empty, false, false},
        {"move", b_move, false, false},
        {"move-move", b_move_move, false, false},
        {"line", b_lines, false, false},
        {"quad", b_quad, false, false},
        {"cubic", b_cubic, false, false},
        {"close", b_four_lines_closed, false, false},
        {"close-close", b_close_close, false, false},
        {"close-then-line", b_close_line, false, false},
        {"close-then-move", b_move_close_move, false, false},
        {"move-close", b_move_close, false, false},
        {"line-move-close", b_line_then_move_close, false, false},
        {"two-subpaths-close", b_two_subpaths_close, false, false},
        {"rect", b_rect, false, false},
        {"rect-negative", b_rect_negative, false, false},
        {"rects", b_rects, false, false},
        {"add-lines-3", b_add_lines_3, false, false},
        {"ellipse", b_ellipse, false, false},
        {"rounded-small", b_rounded_small, false, false},
    };
    char a[256];

    for (size_t i = 0; i < COUNT(cases); i++) {
        CGMutablePathRef path = make(cases[i].build);
        probe_note("current", "case=%s current=%s", cases[i].name,
                   cg_point(a, CGPathGetCurrentPoint(path)));
        CGPathRelease(path);
    }
    for (size_t i = 0; i < COUNT(arc_cases); i++) {
        if (!arc_cases[i].child && (i < 2 || arc_cases[i].transformed)) {
            CGMutablePathRef path;
            arc_now = &arc_cases[i];
            path = make(b_arc);
            probe_note("current", "case=arc-%s current=%s", arc_now->name,
                       cg_point(a, CGPathGetCurrentPoint(path)));
            CGPathRelease(path);
        }
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    check_build();
    check_arc();
    check_transform();
    run_all("box", box_cases, COUNT(box_cases));
    check_is_rect();
    check_contains();
    check_equal();
    check_copy();
    check_dash();
    check_stroke();
    check_flatten();
    run_all("nan", nan_cases, COUNT(nan_cases));
    run_check = "nan";
    run_name = "rect-nan-transform";
    run_build = b_rect;
    cg_child("nan", "rect-nan-transform", nan_transform);
    check_current();
    return 0;
}
