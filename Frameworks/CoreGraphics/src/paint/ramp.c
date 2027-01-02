// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ramp.h"

#include <stdlib.h>

static int compare(const void *a, const void *b)
{
    const struct ramp_stop *x = a, *y = b;

    if (x->place != y->place)
        return x->place < y->place ? -1 : 1;
    return x->index < y->index ? -1 : x->index > y->index;
}

void ramp_sort(const double *places, size_t count, struct ramp_stop *stops)
{
    for (size_t i = 0; i < count; i++) {
        double place = places[i] > 0 ? places[i] : 0;

        stops[i] = (struct ramp_stop){place < 1 ? place : 1, i};
    }
    qsort(stops, count, sizeof *stops, compare);
}

void ramp_mix(const struct ramp_stop *stops, size_t count, const double *colors, size_t parts,
              double place, size_t *next, double *mixed)
{
    const double *before, *after;
    double part = 0;

    while (*next < count && stops[*next].place <= place)
        ++*next;
    before = colors + parts * stops[*next > 0 ? *next - 1 : 0].index;
    after = colors + parts * stops[*next < count ? *next : count - 1].index;
    if (*next > 0 && *next < count)
        part = (place - stops[*next - 1].place) / (stops[*next].place - stops[*next - 1].place);
    for (size_t i = 0; i < parts; i++)
        mixed[i] = before[i] * (1 - part) + after[i] * part;
}
