// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How long the model takes, beside the goals of Docs/spec/QuartzCore.md, "Performance". It prints
// and never fails. The Objective-C classes on top cost more and are not in these numbers.

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "ca_transaction.h"

enum { LAYERS = 1000, RUNS = 100 };

static void *host_resize(void *context, void *block, size_t old_size, size_t size)
{
    (void)context;
    (void)old_size;
    if (size == 0) {
        free(block);
        return NULL;
    }
    return realloc(block, size);
}

static void nothing(void *context, const void *object)
{
    (void)context;
    (void)object;
}

static void no_arm(void *context, struct ca_thread *thread)
{
    (void)context;
    (void)thread;
}

static void no_send(void *context, struct ca_layer *const *layers, size_t count, double now)
{
    (void)context;
    (void)layers;
    (void)count;
    (void)now;
}

static void no_stop(void *context, const void *object, bool finished)
{
    (void)context;
    (void)object;
    (void)finished;
}

static bool keep(void *context, const void *owner)
{
    (void)context;
    (void)owner;
    return true;
}

static const struct ca_host host = {
    .resize = host_resize,
    .retain = nothing,
    .release = nothing,
    .keep = keep,
    .arm = no_arm,
    .layout = nothing,
    .display = nothing,
    .send = no_send,
    .started = nothing,
    .stopped = no_stop,
    .complete = nothing,
};

static struct ca_layer root;
static struct ca_layer layers[LAYERS];
static struct ca_animation animations[LAYERS];
static struct ca_thread thread = {.host = &host};

static double seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static int by_size(const void *a, const void *b)
{
    double x = *(const double *)a;
    double y = *(const double *)b;
    return (x > y) - (x < y);
}

static void set_positions(int run)
{
    for (int i = 0; i < LAYERS; i++) {
        struct ca_value v = ca_point_value(i, run);
        ca_change(&thread, &layers[i], CA_P_POSITION, &v);
    }
}

static void set_corners(int run)
{
    for (int i = 0; i < LAYERS; i++) {
        struct ca_value v = ca_number(run + 1);
        ca_change(&thread, &layers[i], CA_P_CORNER_RADIUS, &v);
    }
}

static void commit(int run)
{
    ca_flush(&thread, run);
}

static double sink;

static void present(int run)
{
    for (int i = 0; i < LAYERS; i++) {
        struct ca_layer out;
        ca_layer_init(&out, &host, NULL);
        ca_layer_present(&layers[i], run * 0.01, &out);
        sink += ca_layer_get(&out, CA_P_POSITION).point.x;
        ca_layer_destroy(&out);
    }
}

static void hit(int run)
{
    for (int i = 0; i < 10; i++)
        sink += ca_layer_hit(&root, (struct ca_point){run, i}) == &root;
}

static void measure(const char *what, void (*work)(int), void (*before)(int), double divide,
                    const char *unit, double scale, const char *goal)
{
    double times[RUNS];
    for (int run = 0; run < RUNS; run++) {
        if (before != NULL)
            before(run);
        double start = seconds();
        work(run);
        times[run] = (seconds() - start) / divide * scale;
    }
    qsort(times, RUNS, sizeof(times[0]), by_size);
    printf("  %-44s median %8.2f %s, worst %8.2f %s, goal %s\n", what, times[RUNS / 2], unit,
           times[RUNS - 1], unit, goal);
}

int main(void)
{
    ca_layer_init(&root, &host, NULL);
    ca_layer_set_frame(&root, (struct ca_rect){{0, 0}, {1000, 1000}});
    for (int i = 0; i < LAYERS; i++) {
        ca_layer_init(&layers[i], &host, NULL);
        ca_layer_insert(&root, &layers[i], LAYERS);
    }
    printf("  a layer with default style: %zu bytes, goal 256\n", sizeof(struct ca_layer));
    measure("set position, recorded", set_positions, NULL, LAYERS, "ns", 1e9, "100 ns");
    measure("set cornerRadius, recorded", set_corners, NULL, LAYERS, "ns", 1e9, "100 ns");
    measure("commit 1000 layers, without encoding", commit, set_positions, 1, "us", 1e6, "none");
    for (int i = 0; i < LAYERS; i++) {
        animations[i] = (struct ca_animation){.property = CA_P_POSITION,
                                              .media = CA_MEDIA_DEFAULT,
                                              .has_curve = true,
                                              .curve = CA_CURVE_DEFAULT,
                                              .from = ca_point_value(0, 0),
                                              .to = ca_point_value(100, 100)};
        animations[i].media.duration = 2;
        ca_add_animation(&thread, &layers[i], "position", &animations[i], &animations[i], false);
    }
    ca_flush(&thread, 0);
    measure("presentation values of 1000 animated layers", present, NULL, 1, "us", 1e6, "300 us");
    measure("hit test among 1000 sublayers", hit, NULL, 10, "us", 1e6, "none");
    return sink < 0;
}
