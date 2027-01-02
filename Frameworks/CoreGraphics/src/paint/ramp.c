// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ramp.h"

#include <stdlib.h>

void ramp_store_init(struct ramp_store *store)
{
    pthread_mutex_init(&store->lock, NULL);
    store->ramp = NULL;
}

void ramp_store_empty(struct ramp_store *store)
{
    ramp_table_release(store->ramp);
    store->ramp = NULL;
    pthread_mutex_destroy(&store->lock);
}

void ramp_table_release(struct ramp_table *ramp)
{
    if (ramp != NULL && atomic_fetch_sub(&ramp->users, 1) == 1)
        free(ramp);
}

static struct ramp_table *ramp_make(size_t size, size_t parts, ramp_color color, void *info)
{
    struct ramp_table *ramp = malloc(sizeof(*ramp) + size * parts * sizeof(float));
    double *numbers = malloc(parts * sizeof(*numbers));

    if (ramp == NULL || numbers == NULL) {
        free(ramp);
        free(numbers);
        return NULL;
    }
    ramp->size = size;
    ramp->parts = parts;
    atomic_init(&ramp->users, 1);
    for (size_t i = 0; i < size; i++) {
        color(info, ramp_place(i, size), numbers);
        for (size_t part = 0; part < parts; part++)
            ramp->numbers[i * parts + part] = (float)numbers[part];
    }
    free(numbers);
    return ramp;
}

static struct ramp_table *store_take(struct ramp_store *store, size_t size)
{
    struct ramp_table *ramp = store->ramp;

    if (ramp == NULL || ramp->size < size)
        return NULL;
    atomic_fetch_add(&ramp->users, 1);
    return ramp;
}

struct ramp_table *ramp_table_get(struct ramp_store *store, size_t size, size_t parts,
                                  ramp_color color, void *info)
{
    struct ramp_table *ramp, *made, *old = NULL;

    if (store == NULL)
        return ramp_make(size, parts, color, info);
    pthread_mutex_lock(&store->lock);
    ramp = store_take(store, size);
    pthread_mutex_unlock(&store->lock);
    if (ramp != NULL)
        return ramp;
    made = ramp_make(size, parts, color, info);
    if (made == NULL)
        return NULL;
    // Another thread, or the program's function, may have put one there meanwhile.
    pthread_mutex_lock(&store->lock);
    ramp = store_take(store, size);
    if (ramp == NULL) {
        old = store->ramp;
        store->ramp = ramp = made;
        atomic_fetch_add(&made->users, 1);
        made = NULL;
    }
    pthread_mutex_unlock(&store->lock);
    ramp_table_release(old);
    ramp_table_release(made);
    return ramp;
}

static int compare(const void *a, const void *b)
{
    const struct ramp_stop *x = a, *y = b;

    if (x->place != y->place)
        return x->place < y->place ? -1 : 1;
    return x->index < y->index ? -1 : x->index > y->index;
}

void ramp_sort(const double *places, size_t count, struct ramp_stop *stops)
{
    for (size_t i = 0; i < count; i++)
        stops[i] = (struct ramp_stop){places[i], i};
    qsort(stops, count, sizeof *stops, compare);
}

void ramp_mix(const struct ramp_stop *stops, size_t count, const double *colors, size_t parts,
              double place, size_t *next, double *mixed)
{
    const double *before, *after;
    double part = 0;

    while (*next < count && stops[*next].place < place)
        ++*next;
    before = colors + parts * stops[*next > 0 ? *next - 1 : 0].index;
    after = colors + parts * stops[*next < count ? *next : count - 1].index;
    if (*next > 0 && *next < count)
        part = (place - stops[*next - 1].place) / (stops[*next].place - stops[*next - 1].place);
    for (size_t i = 0; i < parts; i++)
        mixed[i] = before[i] * (1 - part) + after[i] * part;
}
