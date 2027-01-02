// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A path: a list of elements and their points, as doubles. It is built by one thread; once
// nobody changes it, any number of threads may read it.
//
// Every function that may need memory returns false when there is none, and then leaves the
// path as it was. What is measured on macOS is cited as probe:check (Docs/DECISIONS.md).

#ifndef PATH_PATH_H
#define PATH_PATH_H

#include <stddef.h>

#include "../geometry/affine.h"

enum path_element { PATH_MOVE, PATH_LINE, PATH_QUAD, PATH_CUBIC, PATH_CLOSE };

// The number of points of each element: 1, 1, 2, 3, 0.
extern const uint8_t path_element_points[5];

struct path {
    uint8_t *elements; // enum path_element
    struct point *points;
    size_t element_count, element_capacity;
    size_t point_count, point_capacity;
    struct point start;   // of the current subpath
    struct point current; // the start again after a close
    bool has_current;
    // Made from another path by dashing, stroking and the like. Such a path is not an empty one
    // even when it has no elements (coregraphics/path:dash, case line-0-0).
    bool derived;
    // The path is one rectangle that was added as such; its corner and size, which is not negative.
    bool is_rect;
    struct point rect_origin, rect_size;
    bool rect_after_move; // the same, but a move that it replaced came first
    struct box box; // of all points but that of a move at the end, which the next one replaces
};

void path_init(struct path *path);
void path_destroy(struct path *path);
// Empties the path and keeps its memory.
void path_reset(struct path *path);
// `to` is initialised; its contents are replaced.
bool path_copy(struct path *to, const struct path *from, const struct affine *m);
bool path_equal(const struct path *a, const struct path *b);

// ---- building ----
// `m` is applied to the points as they are added and may be NULL. Line, quad, cubic and
// arc_to need a current point; without one they add nothing and return true. Nothing is added
// either when a move, or the end of a line, quad or cubic, is not finite after the matrix.
// A move right after a move replaces it. After a close the next line, quad or cubic goes on from
// the closed subpath's start, and no move is added for it: every reader knows that.

bool path_move(struct path *path, const struct affine *m, double x, double y);
bool path_line(struct path *path, const struct affine *m, double x, double y);
bool path_quad(struct path *path, const struct affine *m, double cx, double cy, double x, double y);
bool path_cubic(struct path *path, const struct affine *m, double c1x, double c1y, double c2x,
                double c2y, double x, double y);
bool path_close(struct path *path);
// Minimum corner, then maximum x, and closed. A negative width or height is made positive first.
// What is not finite is stored; a matrix with NaN adds nothing.
bool path_rect(struct path *path, const struct affine *m, double x, double y, double w, double h);
// Four cubics from the maximum x towards maximum y, closed.
bool path_ellipse(struct path *path, const struct affine *m, double x, double y, double w,
                  double h);
// From the middle of the side of maximum x towards maximum y. The corner sizes are limited to
// half of the sides; with one that is not above 0 it is a rectangle.
bool path_round_rect(struct path *path, const struct affine *m, double x, double y, double w,
                     double h, double corner_w, double corner_h);
// A line to the arc's start when there is a current point, else a move. Then a cubic for each
// quarter and one for what is left. The end goes round until it lies ahead, clockwise the start
// does; sweeps of more than a full turn are kept, up to 1024 turns. An endless sweep adds
// nothing, one that is NaN no curve. `clockwise` is meant for a system whose y points up.
bool path_arc(struct path *path, const struct affine *m, double x, double y, double radius,
              double start, double end, bool clockwise);
bool path_relative_arc(struct path *path, const struct affine *m, double x, double y, double radius,
                       double start, double delta);
// The arc that touches the lines from the current point to (x1, y1) and from there to (x2, y2),
// with a line to its start.
bool path_arc_to(struct path *path, const struct affine *m, double x1, double y1, double x2,
                 double y2, double radius);
bool path_append(struct path *path, const struct affine *m, const struct path *other);

// ---- asking ----

// The box of all points, control points too; the box of the curve itself. False when the path
// is empty. Coordinates that are not numbers are left out. When no point has any, the minimum is
// infinite and the maximum the negative of it; when only one axis has none, that one is 0 to 0.
bool path_control_box(const struct path *path, struct box *box);
bool path_tight_box(const struct path *path, struct box *box);
// True for a path that was added as one rectangle, and for an axis-aligned one of a move, three
// lines, a fourth one back to the start or not, and a close. `box` may be NULL.
bool path_is_rect(const struct path *path, struct box *box);
// Winding number of the filled path around `p`, `p` mapped by `m` first when it is not NULL.
// Open subpaths count as closed. A point on an edge or a vertex counts as inside by either rule:
// the answer is then an odd number.
int path_winding(const struct path *path, const struct affine *m, struct point p);

// ---- flattening, stroking ----

// Receives a path piece by piece. A function returns false to stop, and then the sender
// returns false. `cubic` may be NULL: the sender then sends lines.
struct path_sink {
    void *context;
    bool (*move)(void *context, struct point p);
    bool (*line)(void *context, struct point p);
    bool (*cubic)(void *context, struct point c1, struct point c2, struct point p);
    bool (*close)(void *context);
};

// Nothing is drawn where a coordinate is larger than this.
#define PATH_REACH 0x1p20

// Sends the path, mapped by `m` (may be NULL), as lines for drawing. A curve, as a cubic, is
// halved until no coordinate of its control points' second differences is above `tolerance`; then
// it is at most 1.07 times that from its line, but for parts that are wholly on one side of what
// can be drawn: those are one line. Allocates nothing. A curve makes at most
// PATH_MAX_SEGMENTS lines; a curve with a point that is not finite is one line to its end.
enum { PATH_MAX_SEGMENTS = 1024 };
bool path_flatten(const struct path *path, const struct affine *m, double tolerance,
                  const struct path_sink *sink);
// The same as a copy of a path is flattened: a curve is cut at equal steps of its parameter into
// the least power of two of lines that keeps it within the size of `threshold` by Wang's bound;
// one line when that is NaN. macOS cuts up to 2^17 for a threshold of 0, this PATH_MAX_SEGMENTS.
bool path_flatten_evenly(const struct path *path, double threshold, const struct path_sink *sink);
// A sink that appends to a path. It takes points that are not finite too.
struct path_sink path_sink_to(struct path *path);

enum stroke_cap { STROKE_CAP_BUTT, STROKE_CAP_ROUND, STROKE_CAP_SQUARE };
enum stroke_join { STROKE_JOIN_MITER, STROKE_JOIN_ROUND, STROKE_JOIN_BEVEL };

struct stroke_style {
    double width;
    enum stroke_cap cap;
    enum stroke_join join;
    double miter_limit;
    const double *dash; // NULL or dash_count lengths, used in turn; on first
    size_t dash_count;
    double dash_phase;
};

// Sends the outline of the stroke of `path`. The stroke is made in the path's own space and
// mapped by `m` (may be NULL) as it is sent. Each open subpath or dash is one closed outline, its
// left side forwards and its right side backwards; each closed subpath is two. Filled with the
// winding rule they are the stroke. Where the path bends more tightly than half the width, and
// beside the inner side of a corner with a short side, the outline crosses itself as macOS's does.
// Curves are sent as cubics, or as path_flatten cuts them with `tolerance` after the mapping when
// the sink takes none.
// The sign of the width does not count. A width of 0 gives an outline without an area, and one
// that is not finite points that are not. A subpath of one point has the direction of (1, 1):
// a dot for round caps, a square on its corner for square caps, nothing for butt caps.
bool path_stroke(const struct path *path, const struct stroke_style *style, const struct affine *m,
                 double tolerance, const struct path_sink *sink);
// Sends the line that the pen of such a stroke follows: its dashes, or the path, as path_flatten
// cuts them with `tolerance`. Width, caps and joins have no part in it, and a subpath of one point
// sends a line to that point.
bool path_stroke_center(const struct path *path, const struct stroke_style *style,
                        const struct affine *m, double tolerance, const struct path_sink *sink);
// The part of that line that is dash and not gap, when the pattern is so fine that
// path_stroke_center sends the path itself; otherwise 1.
double path_stroke_share(const struct stroke_style *style, const struct affine *m);
// Appends the dashes of `path`, mapped by `m` (may be NULL), to `to`. They are open subpaths, and
// parts of curves are curves. On a closed subpath the first dash starts at its start and the last
// one ends there. False without memory, and then some of them may have been added.
// In a pattern a negative length counts as a positive one, and a dash of 0 is 2^-16 long. A
// length or phase that is not finite: no pattern, and the path is appended as it is. Lengths that
// are all 0: nothing is. A subpath makes at most 1,000,000 dashes, fewer on a long curve; the
// rest of it is then solid.
bool path_dash(struct path *to, const struct path *path, const double *dash, size_t dash_count,
               double phase, const struct affine *m);

#endif
