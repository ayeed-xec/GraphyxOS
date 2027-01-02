// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A value of a layer's property: what it is, its parts by key path, and the arithmetic that
// animations need of it.

#ifndef CA_VALUE_H
#define CA_VALUE_H

#include "ca_transform.h"

enum ca_type {
    CA_NONE, // no value; an animation's nil
    CA_NUMBER,
    CA_POINT,
    CA_SIZE,
    CA_RECT,
    CA_VECTOR, // three numbers, for a value function
    CA_COLOR,
    CA_TRANSFORM,
    CA_OBJECT, // a reference that the core neither keeps nor reads
};

struct ca_color {
    double red, green, blue, alpha; // not multiplied by alpha
    const void *source;             // the program's color object; NULL for a computed one
};

struct ca_value {
    enum ca_type type;
    union {
        double number;
        struct ca_point point;
        struct ca_size size;
        struct ca_rect rect;
        struct ca_vector3 vector;
        struct ca_color color;
        struct ca_transform transform;
        const void *object;
    };
};

#define CA_NO_VALUE ((struct ca_value){.type = CA_NONE})

struct ca_value ca_number(double v);
struct ca_value ca_point_value(double x, double y);
struct ca_value ca_size_value(double width, double height);
struct ca_value ca_rect_value(double x, double y, double width, double height);
struct ca_value ca_color_value(double red, double green, double blue, double alpha);
struct ca_value ca_transform_value(struct ca_transform t);

bool ca_value_equal(const struct ca_value *a, const struct ca_value *b);

// From a at 0 to b at 1, and past them. Colors are mixed multiplied by their alpha. What cannot be
// mixed, and values of two types, are a before the middle and b from there.
struct ca_value ca_value_mix(const struct ca_value *a, const struct ca_value *b, double t);
// A transform is put before the base: it acts in the base's own space. Of two types, or of what
// cannot be added, the sum is the delta.
struct ca_value ca_value_add(const struct ca_value *base, const struct ca_value *delta);
// What gives `sum` when `delta` is added to it.
struct ca_value ca_value_subtract(const struct ca_value *sum, const struct ca_value *delta);
// The value added to itself: 0 times is nothing at all, for a transform the identity.
struct ca_value ca_value_times(const struct ca_value *v, double times);
// How far apart, for an even pace.
double ca_value_distance(const struct ca_value *a, const struct ca_value *b);

// The fields that a key path names after the property.
enum ca_field {
    CA_FIELD_WHOLE,
    CA_FIELD_X,
    CA_FIELD_Y,
    CA_FIELD_WIDTH,
    CA_FIELD_HEIGHT,
    CA_FIELD_ORIGIN,
    CA_FIELD_ORIGIN_X,
    CA_FIELD_ORIGIN_Y,
    CA_FIELD_SIZE,
    CA_FIELD_SIZE_WIDTH,
    CA_FIELD_SIZE_HEIGHT,
    CA_FIELD_ROTATION,
    CA_FIELD_ROTATION_X,
    CA_FIELD_ROTATION_Y,
    CA_FIELD_ROTATION_Z,
    CA_FIELD_SCALE,
    CA_FIELD_SCALE_X,
    CA_FIELD_SCALE_Y,
    CA_FIELD_SCALE_Z,
    CA_FIELD_TRANSLATION,
    CA_FIELD_TRANSLATION_X,
    CA_FIELD_TRANSLATION_Y,
    CA_FIELD_TRANSLATION_Z,
};

// "rotation.z" of a transform, "size.width" of a rectangle. False for a name it has not.
bool ca_field_find(enum ca_type type, const char *name, enum ca_field *field);
enum ca_type ca_field_type(enum ca_type whole, enum ca_field field);
struct ca_value ca_value_get(const struct ca_value *whole, enum ca_field field);
// False, and nothing changed, when the part has the wrong type.
bool ca_value_set(struct ca_value *whole, enum ca_field field, const struct ca_value *part);

#endif
