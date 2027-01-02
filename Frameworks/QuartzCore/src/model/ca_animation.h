// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What an animation makes of a layer's values at a time. The same code gives the program its
// presentation layer and the render side its frame (ADR-963).

#ifndef CA_ANIMATION_H
#define CA_ANIMATION_H

#include <stddef.h>

#include "ca_timing.h"
#include "ca_value.h"

enum ca_animation_kind {
    CA_ANIMATION_BASIC,
    CA_ANIMATION_SPRING,
    CA_ANIMATION_KEYFRAMES,
    CA_ANIMATION_GROUP,
};

enum ca_function {
    CA_FUNCTION_NONE,
    CA_FUNCTION_ROTATE_X,
    CA_FUNCTION_ROTATE_Y,
    CA_FUNCTION_ROTATE_Z,
    CA_FUNCTION_SCALE,
    CA_FUNCTION_SCALE_X,
    CA_FUNCTION_SCALE_Y,
    CA_FUNCTION_SCALE_Z,
    CA_FUNCTION_TRANSLATE,
    CA_FUNCTION_TRANSLATE_X,
    CA_FUNCTION_TRANSLATE_Y,
    CA_FUNCTION_TRANSLATE_Z,
};

// A transform from a number, or from a vector for SCALE and TRANSLATE. No value for the wrong type.
struct ca_value ca_function_apply(enum ca_function function, const struct ca_value *v);

enum ca_calculation {
    CA_CALCULATION_LINEAR,
    CA_CALCULATION_DISCRETE,
    CA_CALCULATION_PACED,
    CA_CALCULATION_CUBIC,
    CA_CALCULATION_CUBIC_PACED,
};

enum ca_path_kind {
    CA_PATH_MOVE,
    CA_PATH_LINE,
    CA_PATH_QUAD,
    CA_PATH_CUBIC,
    CA_PATH_CLOSE,
};

struct ca_path_element {
    enum ca_path_kind kind;
    struct ca_point points[3]; // one, one, two, three and none of them; the last is the end
};

// Everything is the caller's and must stay while it is used. An array that does not fit the rest
// is not used, as if it was not there.
struct ca_keyframes {
    const struct ca_value *values;
    size_t count;
    const struct ca_path_element *path; // goes before values
    size_t path_count;
    const double *times;
    size_t time_count;
    const struct ca_curve *curves; // one for each way between two values
    size_t curve_count;
    enum ca_calculation calculation;
    const double *tension; // these three have `count` numbers each, or are NULL
    const double *continuity;
    const double *bias;
    bool rotates; // along the path
    bool reversed;
};

// The value at 0..1 of the run, and the angle of the path there. False without values.
bool ca_keyframes_at(const struct ca_keyframes *k, double progress, struct ca_value *value,
                     double *angle);

struct ca_animation {
    enum ca_animation_kind kind;
    struct ca_media media;
    bool has_curve;
    struct ca_curve curve;

    unsigned property; // the caller's number for it
    enum ca_field field;
    bool additive;
    bool cumulative;
    enum ca_function function;

    struct ca_value from, to, by; // BASIC and SPRING; CA_NONE for nil
    struct ca_value previous;     // the property before the change that made the animation
    struct ca_spring spring;
    struct ca_keyframes keyframes;
    const struct ca_animation *const *children; // GROUP
    size_t child_count;
};

// Where the values are.
struct ca_target {
    void *context;
    // CA_NONE when there is no such property.
    struct ca_value (*get)(void *context, unsigned property);
    void (*set)(void *context, unsigned property, const struct ca_value *value);
    // Turns the layer, for a path with a rotation mode. May be NULL.
    void (*turn)(void *context, double angle);
};

// Puts the animation on at the time of its layer. Returns its phase.
enum ca_phase ca_animation_apply(const struct ca_animation *animation, double time,
                                 const struct ca_target *target);

#endif
