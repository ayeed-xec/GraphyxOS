// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The matrices, against the definitions computed a second way: products entry by entry,
// rotations by Rodrigues' formula on a vector, inverses by Gauss's elimination.

#include "check.h"
#include "ca_transform.h"

static void same(const struct ca_transform *a, const struct ca_transform *b, double off)
{
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++)
            NEAR(a->m[i][j], b->m[i][j], off);
    }
}

static struct ca_transform any(double size)
{
    struct ca_transform t;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++)
            t.m[i][j] = random_in(-size, size);
    }
    return t;
}

static bool eliminate(struct ca_transform a, struct ca_transform *inverse)
{
    struct ca_transform b = ca_transform_identity;
    for (int c = 0; c < 4; c++) {
        int best = c;
        for (int r = c + 1; r < 4; r++) {
            if (fabs(a.m[r][c]) > fabs(a.m[best][c]))
                best = r;
        }
        if (a.m[best][c] == 0)
            return false;
        for (int j = 0; j < 4; j++) {
            double x = a.m[c][j];
            a.m[c][j] = a.m[best][j];
            a.m[best][j] = x;
            x = b.m[c][j];
            b.m[c][j] = b.m[best][j];
            b.m[best][j] = x;
        }
        double pivot = a.m[c][c];
        for (int j = 0; j < 4; j++) {
            a.m[c][j] /= pivot;
            b.m[c][j] /= pivot;
        }
        for (int r = 0; r < 4; r++) {
            double k = a.m[r][c];
            for (int j = 0; r != c && j < 4; j++) {
                a.m[r][j] -= k * a.m[c][j];
                b.m[r][j] -= k * b.m[c][j];
            }
        }
    }
    *inverse = b;
    return true;
}

static void makes(void)
{
    struct ca_transform t = ca_transform_translation(1.5, -2.5, 3.5);
    CHECK(t.m[3][0] == 1.5 && t.m[3][1] == -2.5 && t.m[3][2] == 3.5 && t.m[0][0] == 1);
    CHECK(!ca_transform_is_affine(&t) && !ca_transform_is_identity(&t));
    t = ca_transform_scaling(2, -3, 1);
    CHECK(t.m[0][0] == 2 && t.m[1][1] == -3 && ca_transform_is_affine(&t));
    t = ca_transform_rotation(0.3, 0, 0, 1);
    CHECK(t.m[0][0] == cos(0.3) && t.m[0][1] == sin(0.3) && t.m[1][0] == -sin(0.3));
    CHECK(ca_transform_is_affine(&t));
    t = ca_transform_rotation(1, 0, 0, 0);
    CHECK(ca_transform_is_identity(&t));
    t = ca_transform_rotation(1, (double)NAN, 0, 0);
    CHECK(ca_transform_is_identity(&t));
    // A quarter turn about each axis carries the next axis to the one after it.
    struct ca_transform q = ca_transform_rotation(M_PI_2, 1, 0, 0);
    NEAR(q.m[1][2], 1, 1e-15);
    q = ca_transform_rotation(M_PI_2, 0, 1, 0);
    NEAR(q.m[2][0], 1, 1e-15);
    q = ca_transform_rotation(M_PI_2, 0, 0, 1);
    NEAR(q.m[0][1], 1, 1e-15);
    struct ca_transform zero = ca_transform_identity;
    struct ca_transform minus = zero;
    minus.m[0][1] = -0.0;
    CHECK(ca_transform_equal(&zero, &minus));
    minus.m[0][1] = (double)NAN;
    CHECK(!ca_transform_equal(&minus, &minus));
    for (int n = 0; n < 500; n++) {
        double a[3] = {random_in(-3, 3), random_in(-3, 3), random_in(-3, 3)};
        double v[3] = {random_in(-9, 9), random_in(-9, 9), random_in(-9, 9)};
        double angle = random_in(-7, 7);
        t = ca_transform_rotation(angle, a[0], a[1], a[2]);
        double l = sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        double k[3] = {a[0] / l, a[1] / l, a[2] / l};
        double along = k[0] * v[0] + k[1] * v[1] + k[2] * v[2];
        double cross[3] = {k[1] * v[2] - k[2] * v[1], k[2] * v[0] - k[0] * v[2],
                           k[0] * v[1] - k[1] * v[0]};
        for (int j = 0; j < 3; j++) {
            double want =
                v[j] * cos(angle) + cross[j] * sin(angle) + k[j] * along * (1 - cos(angle));
            NEAR(v[0] * t.m[0][j] + v[1] * t.m[1][j] + v[2] * t.m[2][j], want, 1e-13);
        }
    }
}

static void products(void)
{
    for (int n = 0; n < 500; n++) {
        struct ca_transform a = any(5);
        struct ca_transform b = any(5);
        struct ca_transform c = ca_transform_concat(&a, &b);
        for (int i = 0; i < 4; i++) {
            for (int j = 0; j < 4; j++) {
                double want = 0;
                for (int k = 0; k < 4; k++)
                    want += a.m[i][k] * b.m[k][j];
                NEAR(c.m[i][j], want, 1e-13);
            }
        }
        struct ca_transform inverse;
        struct ca_transform want;
        if (!eliminate(a, &want))
            continue;
        CHECK(ca_transform_invert(&a, &inverse));
        double size = 0;
        for (int i = 0; i < 16; i++)
            size = fmax(size, fabs(want.m[i / 4][i % 4]));
        same(&inverse, &want, 1e-12 * (1 + size * size));
    }
    struct ca_transform flat = ca_transform_scaling(0, 1, 1);
    struct ca_transform out;
    CHECK(!ca_transform_invert(&flat, &out) && ca_transform_equal(&flat, &out));
    flat = any(3);
    for (int j = 0; j < 4; j++)
        flat.m[2][j] = 0;
    CHECK(!ca_transform_invert(&flat, &out) && ca_transform_equal(&flat, &out));
    flat = ca_transform_scaling(2, 4, 8);
    CHECK(ca_transform_invert(&flat, &out));
    CHECK(out.m[0][0] == 0.5 && out.m[1][1] == 0.25 && out.m[2][2] == 0.125);
}

static void points(void)
{
    struct ca_point p;
    struct ca_transform t = ca_transform_translation(10, 20, 30);
    CHECK(ca_transform_point(&t, (struct ca_point){1, 2}, &p) && p.x == 11 && p.y == 22);
    CHECK(ca_transform_point_back(&t, p, &p) && p.x == 1 && p.y == 2);
    // Seen edge on, no point of the plane is in front of another.
    t = ca_transform_rotation(M_PI_2, 0, 1, 0);
    t.m[0][0] = 0;
    CHECK(!ca_transform_point_back(&t, (struct ca_point){1, 2}, &p));
    // Behind the eye.
    t = ca_transform_identity;
    t.m[0][3] = -0.01;
    CHECK(ca_transform_point(&t, (struct ca_point){50, 2}, &p) && p.x == 100 && p.y == 4);
    CHECK(!ca_transform_point(&t, (struct ca_point){100, 0}, &p));
    CHECK(!ca_transform_point(&t, (struct ca_point){200, 0}, &p));
    unsigned met = 0;
    for (int n = 0; n < 1000; n++) {
        t = ca_transform_rotation(random_in(-1, 1), random_in(-1, 1), random_in(-1, 1), 1);
        struct ca_transform eye = ca_transform_identity;
        eye.m[2][3] = -1.0 / 500;
        struct ca_transform move =
            ca_transform_translation(random_in(-50, 50), 7, random_in(-50, 50));
        t = ca_transform_concat(&t, &move);
        t = ca_transform_concat(&t, &eye);
        struct ca_point from = {random_in(-100, 100), random_in(-100, 100)};
        struct ca_point to;
        if (!ca_transform_point(&t, from, &to) || !ca_transform_point_back(&t, to, &p))
            continue;
        met++;
        NEAR(p.x, from.x, 1e-9);
        NEAR(p.y, from.y, 1e-9);
    }
    CHECK(met > 900);
}

static void parts(void)
{
    struct ca_transform_parts p;
    struct ca_transform t = ca_transform_scaling(-1, 1, 1);
    CHECK(ca_transform_decompose(&t, &p) && p.scale.x == -1 && p.scale.y == 1 && p.scale.z == 1);
    NEAR(p.rotation.w, 1, 0);
    t = ca_transform_scaling(0, 1, 1);
    CHECK(!ca_transform_decompose(&t, &p));
    for (int n = 0; n < 1000; n++) {
        t = any(3);
        t.m[3][3] = 1;
        if (n % 2 == 0)
            t.m[0][3] = t.m[1][3] = t.m[2][3] = 0;
        struct ca_transform_parts q;
        if (!ca_transform_decompose(&t, &q))
            continue;
        double smallest = fmin(fabs(q.scale.x), fmin(fabs(q.scale.y), fabs(q.scale.z)));
        if (smallest < 0.05 || fabs(q.perspective[3]) > 50)
            continue;
        struct ca_transform back = ca_transform_recompose(&q);
        same(&back, &t, 1e-9);
    }
    for (int n = 0; n < 500; n++) {
        struct ca_vector3 a = {random_in(-3.1, 3.1), random_in(-1.5, 1.5), random_in(-3.1, 3.1)};
        struct ca_quaternion q = ca_quaternion_from_angles(a);
        struct ca_vector3 b = ca_quaternion_angles(q);
        // The other way to say the same turn; the one that turns less is read back.
        struct ca_vector3 c = {a.x - copysign(M_PI, a.x), copysign(M_PI, a.y) - a.y,
                               a.z - copysign(M_PI, a.z)};
        if (fabs(c.x) + fabs(c.y) + fabs(c.z) < fabs(a.x) + fabs(a.y) + fabs(a.z))
            a = c;
        NEAR(b.x, a.x, 1e-12);
        NEAR(b.y, a.y, 1e-12);
        NEAR(b.z, a.z, 1e-12);
        // x first, then y, then z.
        struct ca_transform x = ca_transform_rotation(a.x, 1, 0, 0);
        struct ca_transform y = ca_transform_rotation(a.y, 0, 1, 0);
        struct ca_transform z = ca_transform_rotation(a.z, 0, 0, 1);
        struct ca_transform want = ca_transform_concat(&x, &y);
        want = ca_transform_concat(&want, &z);
        p = (struct ca_transform_parts){.scale = {1, 1, 1},
                                        .across_y = 1,
                                        .across_z = 1,
                                        .rotation = q,
                                        .perspective = {0, 0, 0, 1}};
        t = ca_transform_recompose(&p);
        same(&t, &want, 1e-14);
    }
    struct ca_vector3 up =
        ca_quaternion_angles(ca_quaternion_from_angles((struct ca_vector3){0, M_PI_2, 1}));
    NEAR(up.x, 0, 0);
    NEAR(up.y, M_PI_2, 0);
    NEAR(up.z, 1, 1e-12);
}

static void mixes(void)
{
    struct ca_transform one = ca_transform_identity;
    struct ca_transform other = ca_transform_rotation(M_PI_2, 0, 0, 1);
    struct ca_transform half = ca_transform_mix(&one, &other, 0.5);
    struct ca_transform want = ca_transform_rotation(M_PI_4, 0, 0, 1);
    same(&half, &want, 1e-15);
    CHECK(ca_transform_equal(&(struct ca_transform){{{0}}}, &(struct ca_transform){{{0}}}));
    half = ca_transform_mix(&one, &other, 0);
    CHECK(ca_transform_equal(&half, &one));
    half = ca_transform_mix(&one, &other, 1);
    CHECK(ca_transform_equal(&half, &other));
    // Three quarters forward is one quarter back.
    other = ca_transform_rotation(3 * M_PI_2, 0, 0, 1);
    half = ca_transform_mix(&one, &other, 0.5);
    want = ca_transform_rotation(-M_PI_4, 0, 0, 1);
    same(&half, &want, 1e-15);
    other = ca_transform_scaling(3, 5, 1);
    half = ca_transform_mix(&one, &other, 0.25);
    want = ca_transform_scaling(1.5, 2, 1);
    same(&half, &want, 1e-15);
    other = ca_transform_translation(10, 20, 30);
    half = ca_transform_mix(&one, &other, 0.25);
    want = ca_transform_translation(2.5, 5, 7.5);
    same(&half, &want, 0);
    other = ca_transform_scaling(0, 1, 1);
    half = ca_transform_mix(&one, &other, 0.49);
    CHECK(ca_transform_equal(&half, &one));
    half = ca_transform_mix(&one, &other, 0.5);
    CHECK(ca_transform_equal(&half, &other));
    // Past the end, as a spring goes.
    other = ca_transform_rotation(0.5, 0, 0, 1);
    half = ca_transform_mix(&one, &other, 1.5);
    want = ca_transform_rotation(0.75, 0, 0, 1);
    same(&half, &want, 1e-14);
}

int main(void)
{
    makes();
    products();
    points();
    parts();
    mixes();
    return finish("quartzcore_transform");
}
