// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ca_transform.h"

#include <math.h>

const struct ca_transform ca_transform_identity = {
    {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};

bool ca_transform_equal(const struct ca_transform *a, const struct ca_transform *b)
{
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            if (!(a->m[i][j] == b->m[i][j]))
                return false;
        }
    }
    return true;
}

bool ca_transform_is_identity(const struct ca_transform *t)
{
    return ca_transform_equal(t, &ca_transform_identity);
}

bool ca_transform_is_affine(const struct ca_transform *t)
{
    return t->m[0][2] == 0 && t->m[0][3] == 0 && t->m[1][2] == 0 && t->m[1][3] == 0 &&
           t->m[2][0] == 0 && t->m[2][1] == 0 && t->m[2][2] == 1 && t->m[2][3] == 0 &&
           t->m[3][2] == 0 && t->m[3][3] == 1;
}

struct ca_transform ca_transform_translation(double x, double y, double z)
{
    struct ca_transform t = ca_transform_identity;
    t.m[3][0] = x;
    t.m[3][1] = y;
    t.m[3][2] = z;
    return t;
}

struct ca_transform ca_transform_scaling(double x, double y, double z)
{
    struct ca_transform t = ca_transform_identity;
    t.m[0][0] = x;
    t.m[1][1] = y;
    t.m[2][2] = z;
    return t;
}

static double without_noise(double v)
{
    return fabs(v) < 1e-15 ? 0 : v;
}

struct ca_transform ca_transform_rotation(double angle, double x, double y, double z)
{
    struct ca_transform t = ca_transform_identity;
    double length = sqrt(x * x + y * y + z * z);
    // So short an axis has no direction.
    if (!(length > 1e-8) || !isfinite(length))
        return t;
    x /= length;
    y /= length;
    z /= length;
    // Right angles and whole turns are exact.
    double s = without_noise(sin(angle));
    double c = without_noise(cos(angle));
    double k = 1 - c;
    t.m[0][0] = c + x * x * k;
    t.m[0][1] = x * y * k + z * s;
    t.m[0][2] = x * z * k - y * s;
    t.m[1][0] = x * y * k - z * s;
    t.m[1][1] = c + y * y * k;
    t.m[1][2] = y * z * k + x * s;
    t.m[2][0] = x * z * k + y * s;
    t.m[2][1] = y * z * k - x * s;
    t.m[2][2] = c + z * z * k;
    return t;
}

struct ca_transform ca_transform_concat(const struct ca_transform *a, const struct ca_transform *b)
{
    struct ca_transform r;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            r.m[i][j] = a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] +
                        a->m[i][2] * b->m[2][j] + a->m[i][3] * b->m[3][j];
        }
    }
    return r;
}

bool ca_transform_invert(const struct ca_transform *t, struct ca_transform *out)
{
    const double(*m)[4] = t->m;
    // The 2x2 determinants of the upper two rows and of the lower two.
    double s0 = m[0][0] * m[1][1] - m[1][0] * m[0][1];
    double s1 = m[0][0] * m[1][2] - m[1][0] * m[0][2];
    double s2 = m[0][0] * m[1][3] - m[1][0] * m[0][3];
    double s3 = m[0][1] * m[1][2] - m[1][1] * m[0][2];
    double s4 = m[0][1] * m[1][3] - m[1][1] * m[0][3];
    double s5 = m[0][2] * m[1][3] - m[1][2] * m[0][3];
    double c5 = m[2][2] * m[3][3] - m[3][2] * m[2][3];
    double c4 = m[2][1] * m[3][3] - m[3][1] * m[2][3];
    double c3 = m[2][1] * m[3][2] - m[3][1] * m[2][2];
    double c2 = m[2][0] * m[3][3] - m[3][0] * m[2][3];
    double c1 = m[2][0] * m[3][2] - m[3][0] * m[2][2];
    double c0 = m[2][0] * m[3][1] - m[3][0] * m[2][1];
    double det = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0;
    struct ca_transform r = {{
        {m[1][1] * c5 - m[1][2] * c4 + m[1][3] * c3, -m[0][1] * c5 + m[0][2] * c4 - m[0][3] * c3,
         m[3][1] * s5 - m[3][2] * s4 + m[3][3] * s3, -m[2][1] * s5 + m[2][2] * s4 - m[2][3] * s3},
        {-m[1][0] * c5 + m[1][2] * c2 - m[1][3] * c1, m[0][0] * c5 - m[0][2] * c2 + m[0][3] * c1,
         -m[3][0] * s5 + m[3][2] * s2 - m[3][3] * s1, m[2][0] * s5 - m[2][2] * s2 + m[2][3] * s1},
        {m[1][0] * c4 - m[1][1] * c2 + m[1][3] * c0, -m[0][0] * c4 + m[0][1] * c2 - m[0][3] * c0,
         m[3][0] * s4 - m[3][1] * s2 + m[3][3] * s0, -m[2][0] * s4 + m[2][1] * s2 - m[2][3] * s0},
        {-m[1][0] * c3 + m[1][1] * c1 - m[1][2] * c0, m[0][0] * c3 - m[0][1] * c1 + m[0][2] * c0,
         -m[3][0] * s3 + m[3][1] * s1 - m[3][2] * s0, m[2][0] * s3 - m[2][1] * s1 + m[2][2] * s0},
    }};
    bool good = det != 0 && isfinite(det);
    for (int i = 0; good && i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            r.m[i][j] /= det;
            good = good && isfinite(r.m[i][j]);
        }
    }
    *out = good ? r : *t;
    return good;
}

bool ca_transform_point(const struct ca_transform *t, struct ca_point p, struct ca_point *out)
{
    double w = p.x * t->m[0][3] + p.y * t->m[1][3] + t->m[3][3];
    if (!(w > 0))
        return false;
    struct ca_point r = {(p.x * t->m[0][0] + p.y * t->m[1][0] + t->m[3][0]) / w,
                         (p.x * t->m[0][1] + p.y * t->m[1][1] + t->m[3][1]) / w};
    *out = r;
    return isfinite(r.x) && isfinite(r.y);
}

bool ca_transform_point_back(const struct ca_transform *t, struct ca_point p, struct ca_point *out)
{
    // Without the third row and column the matrix maps the plane to the plane. Solve
    // (x, y, 1) * A = w * (p.x, p.y, 1) for x and y.
    double a = t->m[0][0] - p.x * t->m[0][3];
    double b = t->m[1][0] - p.x * t->m[1][3];
    double c = p.x * t->m[3][3] - t->m[3][0];
    double d = t->m[0][1] - p.y * t->m[0][3];
    double e = t->m[1][1] - p.y * t->m[1][3];
    double f = p.y * t->m[3][3] - t->m[3][1];
    double det = a * e - b * d;
    if (det == 0 || !isfinite(det))
        return false;
    struct ca_point r = {(c * e - b * f) / det, (a * f - c * d) / det};
    *out = r;
    return isfinite(r.x) && isfinite(r.y) && r.x * t->m[0][3] + r.y * t->m[1][3] + t->m[3][3] > 0;
}

static double dot(const double a[3], const double b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static double make_unit(double v[3])
{
    double length = sqrt(dot(v, v));
    for (int i = 0; i < 3; i++)
        v[i] /= length;
    return length;
}

static void take_off(double v[3], const double unit[3], double amount)
{
    for (int i = 0; i < 3; i++)
        v[i] -= unit[i] * amount;
}

static struct ca_quaternion quaternion_from_rows(double r[3][3])
{
    struct ca_quaternion q;
    double trace = r[0][0] + r[1][1] + r[2][2];
    // The largest of the four is found first, so that nothing is divided by a small number.
    if (trace > 0) {
        double s = 2 * sqrt(1 + trace);
        q = (struct ca_quaternion){(r[1][2] - r[2][1]) / s, (r[2][0] - r[0][2]) / s,
                                   (r[0][1] - r[1][0]) / s, s / 4};
    }
    else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        double s = 2 * sqrt(1 + r[0][0] - r[1][1] - r[2][2]);
        q = (struct ca_quaternion){s / 4, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s,
                                   (r[1][2] - r[2][1]) / s};
    }
    else if (r[1][1] > r[2][2]) {
        double s = 2 * sqrt(1 - r[0][0] + r[1][1] - r[2][2]);
        q = (struct ca_quaternion){(r[0][1] + r[1][0]) / s, s / 4, (r[1][2] + r[2][1]) / s,
                                   (r[2][0] - r[0][2]) / s};
    }
    else {
        double s = 2 * sqrt(1 - r[0][0] - r[1][1] + r[2][2]);
        q = (struct ca_quaternion){(r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, s / 4,
                                   (r[0][1] - r[1][0]) / s};
    }
    // A half turn can go either way; a Mac goes down from 0.
    if (trace <= 0 && fabs(q.w) < 1e-12 && q.x + q.y + q.z > 0)
        q = (struct ca_quaternion){-q.x, -q.y, -q.z, -q.w};
    return q;
}

static void quaternion_rows(struct ca_quaternion q, double r[3][3])
{
    r[0][0] = 1 - 2 * (q.y * q.y + q.z * q.z);
    r[0][1] = 2 * (q.x * q.y + q.z * q.w);
    r[0][2] = 2 * (q.x * q.z - q.y * q.w);
    r[1][0] = 2 * (q.x * q.y - q.z * q.w);
    r[1][1] = 1 - 2 * (q.x * q.x + q.z * q.z);
    r[1][2] = 2 * (q.y * q.z + q.x * q.w);
    r[2][0] = 2 * (q.x * q.z + q.y * q.w);
    r[2][1] = 2 * (q.y * q.z - q.x * q.w);
    r[2][2] = 1 - 2 * (q.x * q.x + q.y * q.y);
}

bool ca_transform_decompose(const struct ca_transform *t, struct ca_transform_parts *out)
{
    struct ca_transform n = *t;
    struct ca_transform back;
    if (n.m[3][3] == 0 || !ca_transform_invert(t, &back))
        return false;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++)
            n.m[i][j] /= t->m[3][3];
    }
    struct ca_transform_parts p = {.perspective = {0, 0, 0, 1}};
    if (n.m[0][3] != 0 || n.m[1][3] != 0 || n.m[2][3] != 0) {
        struct ca_transform flat = n;
        flat.m[0][3] = flat.m[1][3] = flat.m[2][3] = 0;
        flat.m[3][3] = 1;
        if (!ca_transform_invert(&flat, &back))
            return false;
        // flat * P = n, where P is the identity but for its last column.
        for (int i = 0; i < 4; i++) {
            p.perspective[i] = back.m[i][0] * n.m[0][3] + back.m[i][1] * n.m[1][3] +
                               back.m[i][2] * n.m[2][3] + back.m[i][3] * n.m[3][3];
        }
    }
    p.translation = (struct ca_vector3){n.m[3][0], n.m[3][1], n.m[3][2]};

    double r[3][3];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++)
            r[i][j] = n.m[i][j];
    }
    p.scale.x = make_unit(r[0]);
    p.scale.y = make_unit(r[1]);
    p.scale.z = make_unit(r[2]);
    p.shear_xy = dot(r[0], r[1]);
    take_off(r[1], r[0], p.shear_xy);
    p.across_y = make_unit(r[1]);
    p.shear_xz = dot(r[0], r[2]);
    take_off(r[2], r[0], p.shear_xz);
    p.shear_yz = dot(r[1], r[2]);
    take_off(r[2], r[1], p.shear_yz);
    p.across_z = make_unit(r[2]);

    double cross[3] = {r[1][1] * r[2][2] - r[1][2] * r[2][1], r[1][2] * r[2][0] - r[1][0] * r[2][2],
                       r[1][0] * r[2][1] - r[1][1] * r[2][0]};
    if (dot(r[0], cross) < 0) {
        p.scale.x = -p.scale.x;
        p.shear_xy = -p.shear_xy;
        p.shear_xz = -p.shear_xz;
        for (int j = 0; j < 3; j++)
            r[0][j] = -r[0][j];
    }
    p.rotation = quaternion_from_rows(r);
    const double all[] = {p.scale.x,        p.scale.y,        p.scale.z,        p.shear_xy,
                          p.shear_xz,       p.shear_yz,       p.across_y,       p.across_z,
                          p.rotation.x,     p.rotation.y,     p.rotation.z,     p.rotation.w,
                          p.perspective[0], p.perspective[1], p.perspective[2], p.perspective[3]};
    for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        if (!isfinite(all[i]))
            return false;
    }
    *out = p;
    return true;
}

struct ca_transform ca_transform_recompose(const struct ca_transform_parts *p)
{
    double r[3][3];
    quaternion_rows(p->rotation, r);
    struct ca_transform t = ca_transform_identity;
    for (int j = 0; j < 3; j++) {
        t.m[0][j] = p->scale.x * r[0][j];
        t.m[1][j] = p->scale.y * (p->across_y * r[1][j] + p->shear_xy * r[0][j]);
        t.m[2][j] =
            p->scale.z * (p->across_z * r[2][j] + p->shear_xz * r[0][j] + p->shear_yz * r[1][j]);
    }
    t.m[3][0] = p->translation.x;
    t.m[3][1] = p->translation.y;
    t.m[3][2] = p->translation.z;
    const double *v = p->perspective;
    if (v[0] != 0 || v[1] != 0 || v[2] != 0 || v[3] != 1) {
        struct ca_transform last = ca_transform_identity;
        for (int i = 0; i < 4; i++)
            last.m[i][3] = v[i];
        t = ca_transform_concat(&t, &last);
    }
    return t;
}

struct ca_vector3 ca_quaternion_angles(struct ca_quaternion q)
{
    double r[3][3];
    quaternion_rows(q, r);
    double s = -r[0][2];
    if (s >= 1 - 1e-15 || s <= -1 + 1e-15) {
        // x and z turn about the same line: all of it is given to z.
        return (struct ca_vector3){0, s > 0 ? M_PI_2 : -M_PI_2, atan2(-r[1][0], r[1][1])};
    }
    struct ca_vector3 a = {atan2(r[1][2], r[2][2]), asin(s), atan2(r[0][1], r[0][0])};
    // Every turn can be said in two ways. The one with less turning is the one to read: a turn of
    // 100 degrees about y is that, and not 80 degrees between two half turns.
    struct ca_vector3 b = {a.x - copysign(M_PI, a.x), copysign(M_PI, a.y) - a.y,
                           a.z - copysign(M_PI, a.z)};
    bool less = fabs(b.x) + fabs(b.y) + fabs(b.z) < fabs(a.x) + fabs(a.y) + fabs(a.z);
    return less ? b : a;
}

// First a, then b.
static struct ca_quaternion quaternion_join(struct ca_quaternion a, struct ca_quaternion b)
{
    return (struct ca_quaternion){b.w * a.x + b.x * a.w + b.y * a.z - b.z * a.y,
                                  b.w * a.y - b.x * a.z + b.y * a.w + b.z * a.x,
                                  b.w * a.z + b.x * a.y - b.y * a.x + b.z * a.w,
                                  b.w * a.w - b.x * a.x - b.y * a.y - b.z * a.z};
}

struct ca_quaternion ca_quaternion_from_angles(struct ca_vector3 angles)
{
    struct ca_quaternion x = {sin(angles.x / 2), 0, 0, cos(angles.x / 2)};
    struct ca_quaternion y = {0, sin(angles.y / 2), 0, cos(angles.y / 2)};
    struct ca_quaternion z = {0, 0, sin(angles.z / 2), cos(angles.z / 2)};
    return quaternion_join(quaternion_join(x, y), z);
}

static double mix(double a, double b, double t)
{
    return a + (b - a) * t;
}

static struct ca_vector3 mix3(struct ca_vector3 a, struct ca_vector3 b, double t)
{
    return (struct ca_vector3){mix(a.x, b.x, t), mix(a.y, b.y, t), mix(a.z, b.z, t)};
}

static struct ca_quaternion slerp(struct ca_quaternion a, struct ca_quaternion b, double t)
{
    double c = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (c < -1e-12) {
        b = (struct ca_quaternion){-b.x, -b.y, -b.z, -b.w};
        c = -c;
    }
    double ka = 1 - t;
    double kb = t;
    if (c < 1 - 1e-12) {
        double angle = acos(c);
        double s = sin(angle);
        ka = sin((1 - t) * angle) / s;
        kb = sin(t * angle) / s;
    }
    struct ca_quaternion q = {ka * a.x + kb * b.x, ka * a.y + kb * b.y, ka * a.z + kb * b.z,
                              ka * a.w + kb * b.w};
    double length = sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return (struct ca_quaternion){q.x / length, q.y / length, q.z / length, q.w / length};
}

struct ca_transform ca_transform_mix(const struct ca_transform *a, const struct ca_transform *b,
                                     double t)
{
    if (t == 0 || ca_transform_equal(a, b))
        return *a;
    if (t == 1)
        return *b;
    struct ca_transform_parts x;
    struct ca_transform_parts y;
    if (!ca_transform_decompose(a, &x) || !ca_transform_decompose(b, &y))
        return t < 0.5 ? *a : *b;
    struct ca_transform_parts r = {
        .scale = mix3(x.scale, y.scale, t),
        .shear_xy = mix(x.shear_xy, y.shear_xy, t),
        .shear_xz = mix(x.shear_xz, y.shear_xz, t),
        .shear_yz = mix(x.shear_yz, y.shear_yz, t),
        .across_y = mix(x.across_y, y.across_y, t),
        .across_z = mix(x.across_z, y.across_z, t),
        .rotation = slerp(x.rotation, y.rotation, t),
        .translation = mix3(x.translation, y.translation, t),
    };
    for (int i = 0; i < 4; i++)
        r.perspective[i] = mix(x.perspective[i], y.perspective[i], t);
    return ca_transform_recompose(&r);
}
