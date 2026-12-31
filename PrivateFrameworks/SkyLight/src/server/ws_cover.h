// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What is seen of rectangles that lie over each other, found row by row. The work grows with
// rows times layers and never with the number of pieces the layers cut each other into, so no
// arrangement of windows makes it explode (ADR-596). Nothing in here knows windows or pixels.

#ifndef WS_COVER_H
#define WS_COVER_H

#include "ws_region.h"

struct ws_cover_layer {
    struct ws_rect bounds; // empty: a layer that is not there
    bool covers;           // hides what is behind it
};

#define WS_COVER_NOTHING SIZE_MAX // instead of a layer: where none covers

struct ws_cover_span {
    size_t layer;
    int32_t left;
    int32_t right; // the first column after it
};

// One band of rows, in all of which the same is seen. Only ws_cover_next changes it.
struct ws_cover {
    int32_t top;
    int32_t bottom; // the first row after it
    // The columns of the area in these rows, from left to right, with a gap between any two.
    // `layer` is of no meaning.
    const struct ws_cover_span *columns;
    size_t column_count;
    // Front to back. Those of covering layers, and of WS_COVER_NOTHING at the end, are exactly
    // where nothing covering is in front; together they fill the columns once. A layer that does
    // not cover has one span when some point of it is seen, and none else: from there to its right
    // edge, also over columns that are hidden or not in the area. Painted from the last to the
    // first, and only within the columns, they give the picture.
    const struct ws_cover_span *spans;
    size_t span_count;
    size_t steps; // what it took to find them: layers and columns gone through

    struct cover_work *work;
};

// Starts at the top of the area, whose rectangles must not overlap. Layers are given front to
// back; both arrays may go after the call. No band has more than `rows_max` rows, at least 1.
// WS_ERR_NO_MEMORY leaves nothing to end.
enum ws_status ws_cover_start(struct ws_cover *cover, const struct ws_rect *area, size_t area_count,
                              const struct ws_cover_layer *layers, size_t count, uint32_t rows_max);
// The next band down that has some of the area. false after the last one. Cannot fail.
bool ws_cover_next(struct ws_cover *cover);
void ws_cover_end(struct ws_cover *cover);

#endif
