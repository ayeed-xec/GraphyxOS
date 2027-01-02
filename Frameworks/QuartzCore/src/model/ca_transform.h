// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The 4x4 matrices of Core Animation. A point is a row and is multiplied from the left, p * M,
// so in concat(a, b) a acts first. Claims are those of Docs/spec/QuartzCore.md.

#ifndef CA_TRANSFORM_H
#define CA_TRANSFORM_H

#include <stdbool.h>

// Laid out as the public structures are. The core has its own, because the render side also runs
// where no framework is.
struct ca_point {
    double x, y;
};

struct ca_size {
    double width, height;
};

struct ca_rect {
    struct ca_point origin;
    struct ca_size size;
};

struct ca_transform {
    double m[4][4]; // m[0][1] is m12
};

struct ca_vector3 {
    double x, y, z;
};

struct ca_quaternion {
    double x, y, z, w;
};

// A matrix in parts: scale first, then shear, rotation, translation and perspective.
struct ca_transform_parts {
    struct ca_vector3 scale;
    // The rows at length 1, along the axes of the rotation: the first is (1, 0, 0), the second
    // (shear_xy, across_y, 0), the third (shear_xz, shear_yz, across_z).
    double shear_xy, shear_xz, shear_yz, across_y, across_z;
    struct ca_quaternion rotation;
    struct ca_vector3 translation;
    double perspective[4];
};

extern const struct ca_transform ca_transform_identity;

bool ca_transform_equal(const struct ca_transform *a, const struct ca_transform *b);
bool ca_transform_is_identity(const struct ca_transform *t);
bool ca_transform_is_affine(const struct ca_transform *t);

struct ca_transform ca_transform_translation(double x, double y, double z);
struct ca_transform ca_transform_scaling(double x, double y, double z);
// About any vector; the identity when its length is 0 or not finite.
struct ca_transform ca_transform_rotation(double angle, double x, double y, double z);
struct ca_transform ca_transform_concat(const struct ca_transform *a, const struct ca_transform *b);
// Writes the inverse, or t itself and false when it has none.
bool ca_transform_invert(const struct ca_transform *t, struct ca_transform *out);

// A point of the plane z = 0, carried over and seen from the front. False when it lies on or
// behind the eye.
bool ca_transform_point(const struct ca_transform *t, struct ca_point p, struct ca_point *out);
// The point of the plane z = 0 that ca_transform_point carries to p. False when there is none.
bool ca_transform_point_back(const struct ca_transform *t, struct ca_point p, struct ca_point *out);

// False when t has no inverse; then it has no parts. A mirrored matrix gets a negative x scale.
bool ca_transform_decompose(const struct ca_transform *t, struct ca_transform_parts *out);
struct ca_transform ca_transform_recompose(const struct ca_transform_parts *parts);

// The rotation as turns about x, then y, then z; of the two ways to say it the one that turns less.
struct ca_vector3 ca_quaternion_angles(struct ca_quaternion q);
struct ca_quaternion ca_quaternion_from_angles(struct ca_vector3 angles);

// Part by part, the rotation along the shorter arc. At 0 and 1 exactly a and b. Where one has no
// parts, a before the middle and b from there.
struct ca_transform ca_transform_mix(const struct ca_transform *a, const struct ca_transform *b,
                                     double t);

#endif
