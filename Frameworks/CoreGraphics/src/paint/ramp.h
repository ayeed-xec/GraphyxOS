// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The colours along a gradient: from a place to numbers, and how finely the places are divided.
// All of it is as coregraphics/gradient shows it on macOS 26.6.2.

#ifndef PAINT_RAMP_H
#define PAINT_RAMP_H

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// A gradient has a table of colours (`steps`, `function`). The first one is that before the start
// and the last one that after the end; each of the others stands for an equal part of the length
// and is the colour of that part's middle.
enum { RAMP_MOST = 4096 };

// How many colours a gradient of `length` pixels has: two more than pixels, in sixteens.
static inline size_t ramp_size(double length)
{
    // The small part is for a length that is a whole number but for its last digits.
    return length < RAMP_MOST - 16 ? ((size_t)ceil(length - 1e-9) + 2 + 15) / 16 * 16 : RAMP_MOST;
}

// The place of a colour, in single precision as a CGFunction is given it: the first is below 0
// and the last above 1 by half a part.
static inline double ramp_place(size_t step, size_t size)
{
    return ((float)step - 0.5f) * (1 / (float)(size - 2));
}

// The colour for a place from 0 to 1. Where two parts meet it is the lower one, and at 0 exactly
// the colour before the start (`ends`, level-from8.5); the small number keeps the last digits of
// the place from deciding that. This is a rounding up, without a call of the C library.
static inline int32_t ramp_step(double place, size_t size)
{
    return (int32_t)(place * (double)(int32_t)(size - 2) + (1 - 1e-9));
}

// The colours of one gradient or shading, in the space they are given in: `size` times `parts`
// numbers. It never changes once it is in a store.
struct ramp_table {
    size_t size, parts;
    _Atomic size_t users;
    float numbers[];
};

// A gradient keeps the longest ramp it was drawn with, and is drawn with it also where a shorter
// one would do; a program's function is not called again either (coregraphics/gradient:circles,
// matrix, function). All zero is an empty store.
struct ramp_store {
    pthread_mutex_t lock;
    struct ramp_table *ramp;
};
void ramp_store_init(struct ramp_store *store);
void ramp_store_empty(struct ramp_store *store);

// Gives the `parts` numbers of each colour; the places rise. It may run a program's code.
typedef void (*ramp_color)(void *info, double place, double *numbers);

// A ramp of at least `size` colours, from the store or made and put there. Without a store it is
// made for this call. NULL without memory. No lock is held while `color` runs.
struct ramp_table *ramp_table_get(struct ramp_store *store, size_t size, size_t parts,
                                  ramp_color color, void *info);
void ramp_table_release(struct ramp_table *ramp); // NULL is allowed

struct ramp_stop {
    double place;
    size_t index; // of its colour
};

// The stops of `count` places in rising order; stops at one place keep their order (`stops`).
void ramp_sort(const double *places, size_t count, struct ramp_stop *stops);

// The colour at `place`, of `parts` numbers: those of the two stops around it, mixed by distance.
// Before the first stop and after the last one their colours go on; where stops share a place, the
// first has it. `colors` has `parts` numbers for each index. The alpha is one more number and the
// others are not multiplied by it (`alpha`). `*next` is 0 for the first call, and then no place is
// below the one before.
void ramp_mix(const struct ramp_stop *stops, size_t count, const double *colors, size_t parts,
              double place, size_t *next, double *mixed);

#endif
