// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The colours along a gradient: from a place between 0 and 1 to numbers, and how finely the places
// are divided. What is said here to be a choice is not measured yet (R319, coregraphics/gradient).

#ifndef PAINT_RAMP_H
#define PAINT_RAMP_H

#include <stdbool.h>
#include <stddef.h>

// A choice: a gradient has this many colours, at equal distances, the first at 0 and the last at 1,
// and a pixel has the nearest one (`steps`).
enum { RAMP_STEPS = 4096 };

static inline double ramp_place(size_t step)
{
    return (double)step / (RAMP_STEPS - 1);
}

// `place` is between 0 and 1.
static inline size_t ramp_step(double place)
{
    return (size_t)(place * (RAMP_STEPS - 1) + 0.5);
}

struct ramp_stop {
    double place;
    size_t index; // of its colour
};

// The stops of `count` places in rising order. A choice (`stops`): a place outside 0 to 1 is moved
// to the end, NaN is 0, and stops at one place keep their order.
void ramp_sort(const double *places, size_t count, struct ramp_stop *stops);

// The colour at `place`, of `parts` numbers: those of the two stops around it, mixed by distance.
// Before the first stop and after the last one their colours go on; where stops share a place, the
// last has it. `colors` has `parts` numbers for each index. A choice (`alpha`): the alpha is one
// more number and the others are not multiplied by it. `*next` is 0 for the first call, and then
// no place is below the one before.
void ramp_mix(const struct ramp_stop *stops, size_t count, const double *colors, size_t parts,
              double place, size_t *next, double *mixed);

#endif
