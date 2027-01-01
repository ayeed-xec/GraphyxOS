// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A path: a list of elements and their points, as doubles. It is built by one thread; once
// nobody changes it, any number of threads may read it.
//
// Every function that may need memory returns false when there is none, and then leaves the
// path as it was. Nothing here rejects NaN or infinite coordinates: they are stored, and each
// reader says what it does with them.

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
// arc_to need a current point; without one they add nothing and return true.
// After a close the next line, quad or cubic starts a new subpath at the closed one's start,
// for which a move is inserted.

bool path_move(struct path *path, const struct affine *m, double x, double y);
bool path_line(struct path *path, const struct affine *m, double x, double y);
bool path_quad(struct path *path, const struct affine *m, double cx, double cy, double x, double y);
bool path_cubic(struct path *path, const struct affine *m, double c1x, double c1y, double c2x,
                double c2y, double x, double y);
bool path_close(struct path *path);
// Minimum corner, then maximum x, and closed. The corners are in the order given: a negative
// width or height is made positive first.
bool path_rect(struct path *path, const struct affine *m, double x, double y, double w, double h);
// Four cubics from the maximum x towards maximum y, closed.
bool path_ellipse(struct path *path, const struct affine *m, double x, double y, double w,
                  double h);
// The corner sizes are limited to half of the sides.
bool path_round_rect(struct path *path, const struct affine *m, double x, double y, double w,
                     double h, double corner_w, double corner_h);
// A line to the arc's start when there is a current point, else a move. One cubic for each
// quarter turn or part of one. Sweeps of more than a full turn: one turn.
// `clockwise` as CGPathAddArc documents it, in a system whose y points up.
bool path_arc(struct path *path, const struct affine *m, double x, double y, double radius,
              double start, double end, bool clockwise);
bool path_relative_arc(struct path *path, const struct affine *m, double x, double y, double radius,
                       double start, double delta);
bool path_arc_to(struct path *path, const struct affine *m, double x1, double y1, double x2,
                 double y2, double radius);
bool path_append(struct path *path, const struct affine *m, const struct path *other);

// ---- asking ----

// The box of all points, control points too; the box of the curve itself. False when the path
// is empty. Points that are not finite are left out.
bool path_control_box(const struct path *path, struct box *box);
bool path_tight_box(const struct path *path, struct box *box);
// True when the path is one axis-aligned rectangle, closed or back at its start.
bool path_is_rect(const struct path *path, struct box *box);
// Winding number of the filled path around `p`, `p` mapped by `m` first when it is not NULL.
// Open subpaths count as closed. A point on an edge belongs to the side of larger x, and of
// larger y: the minimum edges of a rectangle are inside and the maximum edges outside.
int path_winding(const struct path *path, const struct affine *m, struct point p);

// ---- flattening, stroking ----

// Receives a path piece by piece. A function returns false to stop, and then the sender
// returns false. `cubic` may be NULL: the sender then sends lines within its tolerance.
struct path_sink {
    void *context;
    bool (*move)(void *context, struct point p);
    bool (*line)(void *context, struct point p);
    bool (*cubic)(void *context, struct point c1, struct point c2, struct point p);
    bool (*close)(void *context);
};

// Sends the path, mapped by `m` (may be NULL), as lines at most `tolerance` from the curve.
// Allocates nothing. A curve makes at most PATH_MAX_SEGMENTS lines; a curve with a point that
// is not finite is sent as one line to its end.
enum { PATH_MAX_SEGMENTS = 1024 };
bool path_flatten(const struct path *path, const struct affine *m, double tolerance,
                  const struct path_sink *sink);
// A sink that appends to a path.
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
// mapped by `m` (may be NULL) as it is sent; `tolerance` is measured after the mapping. Filled
// with the winding rule, the outline paints each point within half the width once. Each open
// subpath or dash is one closed outline, each closed subpath two.
// A width that is not finite or not above 0 sends nothing. A subpath of one point sends a dot
// for round caps, a square along x for square caps and nothing for butt caps.
// A dash pattern with a negative or non-finite length, or whose sum is 0, counts as none.
// A subpath makes at most 1,000,000 dashes; the rest of it is then sent solid.
bool path_stroke(const struct path *path, const struct stroke_style *style, const struct affine *m,
                 double tolerance, const struct path_sink *sink);
// Sends the dashes of `path` as open subpaths of lines, along the centre line.
bool path_dash(const struct path *path, const double *dash, size_t dash_count, double phase,
               const struct affine *m, double tolerance, const struct path_sink *sink);

#endif
