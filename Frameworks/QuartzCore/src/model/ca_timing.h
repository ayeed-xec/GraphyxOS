// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Time: how a layer or an animation makes its own time from its parent's, where in its run an
// animation is, the curve of a timing function, and the motion of a spring.

#ifndef CA_TIMING_H
#define CA_TIMING_H

#include <stdbool.h>

enum ca_fill {
    CA_FILL_REMOVED = 0,
    CA_FILL_FORWARDS = 1,
    CA_FILL_BACKWARDS = 2,
    CA_FILL_BOTH = 3,
};

struct ca_media {
    double begin;
    double duration;
    double speed;
    double offset;
    double repeat_count;    // 0: not given
    double repeat_duration; // 0: not given; goes before repeat_count
    bool autoreverses;
    enum ca_fill fill;
};

#define CA_MEDIA_DEFAULT ((struct ca_media){.speed = 1})

// The layer's time, and back. Back is impossible with speed 0: it gives the begin time.
double ca_media_local(const struct ca_media *media, double parent);
double ca_media_parent(const struct ca_media *media, double local);

enum ca_phase {
    CA_PHASE_BEFORE,
    CA_PHASE_ACTIVE,
    CA_PHASE_AFTER,
};

struct ca_moment {
    enum ca_phase phase;
    bool shown;      // active, or kept by the fill mode
    double progress; // 0..1 of one run, also while it plays backwards; at an end just short of it
    double repeat;   // how many whole units were finished before this one
};

// Where an animation is at its parent's time. Its time offset moves the place in the run and
// wraps around; it does not move the end. A speed below 0 plays the run from its end.
struct ca_moment ca_media_moment(const struct ca_media *media, double parent);
// From begin to end in the parent's time; infinite with speed 0.
double ca_media_length(const struct ca_media *media);

struct ca_curve {
    float x1, y1, x2, y2;
};

#define CA_CURVE_LINEAR ((struct ca_curve){0, 0, 1, 1})
#define CA_CURVE_EASE_IN ((struct ca_curve){0.42f, 0, 1, 1})
#define CA_CURVE_EASE_OUT ((struct ca_curve){0, 0, 0.58f, 1})
#define CA_CURVE_EASE_IN_OUT ((struct ca_curve){0.42f, 0, 0.58f, 1})
#define CA_CURVE_DEFAULT ((struct ca_curve){0.25f, 0.1f, 0.25f, 1})

// The y of the curve at the x given; both are limited to 0..1. Within 1e-5 in x.
double ca_curve_at(struct ca_curve curve, double x);

struct ca_spring {
    double mass;
    double stiffness;
    double damping;
    double velocity; // whole ways a second, positive towards the target
    bool allows_overdamping;
};

#define CA_SPRING_DEFAULT ((struct ca_spring){.mass = 1, .stiffness = 100, .damping = 10})

// How much of the way is done after some seconds: 0 at the start, 1 at rest.
double ca_spring_at(const struct ca_spring *spring, double seconds);
// When a thousandth of the way is left, by the envelope of a swing, or else by steps of a tenth of
// a second. FLT_MAX without damping.
double ca_spring_settling(const struct ca_spring *spring);
struct ca_spring ca_spring_from_duration(double duration, double bounce);

#endif
