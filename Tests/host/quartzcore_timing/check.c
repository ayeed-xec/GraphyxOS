// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Time: the curves against a bisection in long double, as near as their solver goes (1e-5 in x),
// runs against values worked out by hand, springs against their equation of motion integrated in
// small steps.

#include <float.h>

#include "ca_timing.h"
#include "check.h"

static double by_bisection(struct ca_curve c, double x)
{
    long double low = 0;
    long double high = 1;
    long double x1 = (long double)c.x1;
    long double y1 = (long double)c.y1;
    long double x2 = (long double)c.x2;
    long double y2 = (long double)c.y2;
    for (int i = 0; i < 100; i++) {
        long double s = (low + high) / 2;
        long double r = 1 - s;
        if (3 * r * r * s * x1 + 3 * r * s * s * x2 + s * s * s < (long double)x)
            low = s;
        else
            high = s;
    }
    long double r = 1 - low;
    return (double)(3 * r * r * low * y1 + 3 * r * low * low * y2 + low * low * low);
}

// The solver may be 1e-5 off in x, and what it gives is limited to 0..1.
static void curve_near(struct ca_curve c, double x, int line)
{
    double y = by_bisection(c, x);
    double off = fmax(fabs(by_bisection(c, x - 1e-5) - y), fabs(by_bisection(c, x + 1e-5) - y));
    near_at(ca_curve_at(c, x), fmin(fmax(y, 0), 1), 1.1 * off + 1e-8, "curve", line);
}

static void curves(void)
{
    const struct ca_curve named[] = {
        CA_CURVE_LINEAR,  CA_CURVE_EASE_IN,          CA_CURVE_EASE_OUT,    CA_CURVE_EASE_IN_OUT,
        CA_CURVE_DEFAULT, {0.5f, -0.5f, 0.5f, 1.5f}, {0.1f, 0.9f, 0.2f, 1}};
    for (unsigned i = 0; i < sizeof(named) / sizeof(named[0]); i++) {
        CHECK(ca_curve_at(named[i], 0) == 0 && ca_curve_at(named[i], 1) == 1);
        CHECK(ca_curve_at(named[i], -1) == 0 && ca_curve_at(named[i], 2) == 1);
        for (int k = 1; k < 1000; k++)
            curve_near(named[i], k / 1000.0, __LINE__);
    }
    for (int k = 0; k <= 16; k++)
        NEAR(ca_curve_at(CA_CURVE_LINEAR, k / 16.0), k / 16.0, 1e-5);
    // Control points are float, and 0.42f + 0.58f is not quite 1.
    NEAR(ca_curve_at(CA_CURVE_EASE_IN_OUT, 0.5), 0.5, 1e-7);
    NEAR(ca_curve_at((struct ca_curve){0.25f, 0, 0.75f, 1}, 0.5), 0.5, 1e-15);
    // No overshoot, whatever the control points say.
    CHECK(ca_curve_at((struct ca_curve){0.5f, -0.5f, 0.5f, 1.5f}, 0.125) == 0);
    CHECK(ca_curve_at((struct ca_curve){0.5f, -0.5f, 0.5f, 1.5f}, 0.875) == 1);
    for (int n = 0; n < 5000; n++) {
        // Kept off the corners, where the slope is without end and the last bits with it.
        struct ca_curve c = {(float)random_in(0.05, 0.95), (float)random_in(-2, 3),
                             (float)random_in(0.05, 0.95), (float)random_in(-2, 3)};
        double x = random_in(0, 1);
        curve_near(c, x, __LINE__);
    }
    CHECK(ca_curve_at(CA_CURVE_EASE_IN, (double)NAN) == 0);
}

static void expect(const struct ca_media *m, double at, enum ca_phase phase, bool shown,
                   double progress, double repeat, int line)
{
    struct ca_moment r = ca_media_moment(m, at);
    check_at(r.phase == phase, "phase", line);
    check_at(r.shown == shown, "shown", line);
    near_at(r.progress, progress, 1e-14, "progress", line);
    near_at(r.repeat, repeat, 0, "repeat", line);
}
#define AT(m, at, phase, shown, progress, repeat)                                                  \
    expect(&(m), (at), CA_PHASE_##phase, (shown), (progress), (repeat), __LINE__)

static void runs(void)
{
    struct ca_media m = CA_MEDIA_DEFAULT;
    m.begin = 1;
    m.duration = 1;
    AT(m, 0.5, BEFORE, false, 0, 0);
    AT(m, 1, ACTIVE, true, 0, 0);
    AT(m, 1.25, ACTIVE, true, 0.25, 0);
    // The end is still shown, and what is shown there is a microsecond before it.
    const double e = 1e-6;
    AT(m, 2, AFTER, true, 1 - e, 0);
    AT(m, 2.001, AFTER, false, 1 - e, 0);
    AT(m, 9, AFTER, false, 1 - e, 0);
    m.fill = CA_FILL_BACKWARDS;
    AT(m, 0.5, BEFORE, true, 0, 0);
    AT(m, 2.5, AFTER, false, 1 - e, 0);
    m.fill = CA_FILL_FORWARDS;
    AT(m, 0.5, BEFORE, false, 0, 0);
    AT(m, 2.5, AFTER, true, 1 - e, 0);
    m.fill = CA_FILL_BOTH;
    AT(m, 0.5, BEFORE, true, 0, 0);
    AT(m, 2.5, AFTER, true, 1 - e, 0);

    m.autoreverses = true;
    AT(m, 1.75, ACTIVE, true, 0.75, 0);
    AT(m, 2, ACTIVE, true, 1 - e, 0);
    AT(m, 2.25, ACTIVE, true, 0.75, 0);
    AT(m, 3, AFTER, true, e, 0);
    m.repeat_count = 1.5;
    AT(m, 3.25, ACTIVE, true, 0.25, 1);
    AT(m, 4, AFTER, true, 1 - e, 1);
    CHECK(ca_media_length(&m) == 3);

    m.autoreverses = false;
    m.repeat_count = 2.5;
    AT(m, 2, ACTIVE, true, 0, 1);
    AT(m, 3.25, ACTIVE, true, 0.25, 2);
    AT(m, 3.5, AFTER, true, 0.5 - e, 2);
    m.repeat_count = 3;
    AT(m, 4, AFTER, true, 1 - e, 2);
    m.repeat_count = 0;
    m.repeat_duration = 0.5;
    AT(m, 1.5, AFTER, true, 0.5 - e, 0);
    m.repeat_duration = 2.5;
    AT(m, 3.25, ACTIVE, true, 0.25, 2);

    m.repeat_duration = 0;
    m.speed = 2;
    AT(m, 1.25, ACTIVE, true, 0.5, 0);
    AT(m, 1.5, AFTER, true, 1 - 2 * e, 0);
    CHECK(ca_media_length(&m) == 0.5);
    m.speed = 1;
    m.offset = 0.25;
    AT(m, 1, ACTIVE, true, 0.25, 0);
    AT(m, 1.5, ACTIVE, true, 0.75, 0);
    AT(m, 1.875, ACTIVE, true, 0.125, 1);
    AT(m, 2, AFTER, true, 0.25 - e, 1);
    m.speed = 0;
    AT(m, 1, ACTIVE, true, 0.25, 0);
    AT(m, 100, ACTIVE, true, 0.25, 0);
    CHECK(isinf(ca_media_length(&m)));
    // Backwards: from the end of the run to its beginning, in the same time.
    m.speed = -2;
    m.offset = 0;
    AT(m, 0.5, BEFORE, true, 0, 0);
    AT(m, 1.125, ACTIVE, true, 0.75, 0);
    AT(m, 1.25, ACTIVE, true, 0.5, 0);
    AT(m, 1.5, AFTER, true, 2 * e, 0);
    CHECK(ca_media_length(&m) == 0.5);

    m = CA_MEDIA_DEFAULT;
    AT(m, 1, AFTER, false, 1, 0);
    m.duration = 1;
    m.repeat_count = INFINITY;
    AT(m, 1e6 + 0.5, ACTIVE, true, 0.5, 1e6);
    CHECK(isinf(ca_media_length(&m)));
    // FLT_MAX is the documented way to say for ever.
    m.repeat_count = 3.4028234663852886e38;
    AT(m, 1e6 + 0.5, ACTIVE, true, 0.5, 1e6);
}

static void layers(void)
{
    // Apple's example for convertTime: an offset of 1 and half the speed make 1.25 of 0.5.
    struct ca_media m = CA_MEDIA_DEFAULT;
    m.offset = 1;
    m.speed = 0.5;
    CHECK(ca_media_local(&m, 0.5) == 1.25);
    CHECK(ca_media_parent(&m, 1.25) == 0.5);
    m.begin = 3;
    CHECK(ca_media_local(&m, 5) == 2);
    m.speed = 0;
    CHECK(ca_media_local(&m, 5) == 1 && ca_media_local(&m, 500) == 1 &&
          ca_media_parent(&m, 1) == 3);
}

static void springs(void)
{
    const struct ca_spring all[] = {
        {1, 100, 10, 0, false}, {1, 100, 1, 0, false},   {1, 100, 0, 0, false},
        {2, 100, 10, 0, false}, {1, 400, 10, 5, false},  {1, 100, 10, -5, false},
        {1, 100, 20, 0, false}, {1, 100, 20, 30, false}, {1, 100, 30, 0, true},
        {1, 100, 60, 10, true}, {0.5, 50, 5, 0, false},
    };
    for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        const struct ca_spring *s = &all[i];
        double x = 0;
        double v = s->velocity;
        const int steps = 1000;
        const double h = 1.0 / steps;
        for (int k = 0; k < 2 * steps; k++) {
            if (k % 50 == 0)
                NEAR(ca_spring_at(s, k * h), x, 1e-7);
#define PULL(x, v) ((s->stiffness * (1 - (x)) - s->damping * (v)) / s->mass)
            double k1 = v;
            double l1 = PULL(x, v);
            double k2 = v + h / 2 * l1;
            double l2 = PULL(x + h / 2 * k1, v + h / 2 * l1);
            double k3 = v + h / 2 * l2;
            double l3 = PULL(x + h / 2 * k2, v + h / 2 * l2);
            double k4 = v + h * l3;
            double l4 = PULL(x + h * k3, v + h * l3);
            x += h / 6 * (k1 + 2 * k2 + 2 * k3 + k4);
            v += h / 6 * (l1 + 2 * l2 + 2 * l3 + l4);
        }
        double rest = ca_spring_settling(s);
        if (s->damping == 0) {
            CHECK(rest == (double)FLT_MAX);
            continue;
        }
        for (int k = 0; k < 200; k++)
            CHECK(fabs(ca_spring_at(s, rest + k * 0.01) - 1) <= 0.001 + 1e-12);
    }
    // Too much damping counts as just enough, unless it is asked for.
    struct ca_spring just = {1, 100, 20, 0, false};
    struct ca_spring much = {1, 100, 50, 0, false};
    CHECK(ca_spring_at(&just, 0.3) == ca_spring_at(&much, 0.3));
    much.allows_overdamping = true;
    CHECK(ca_spring_at(&much, 0.3) < ca_spring_at(&just, 0.3));
    // The two numbers of Apple's page for settlingDuration.
    struct ca_spring page = CA_SPRING_DEFAULT;
    page.damping = 5;
    NEAR(ca_spring_settling(&page), 2.85, 0.005);
    page.damping = 15;
    CHECK(ca_spring_settling(&page) > 1 && ca_spring_settling(&page) < 1.1);
    struct ca_spring made = ca_spring_from_duration(0.5, 0);
    NEAR(made.stiffness, 16 * M_PI * M_PI, 1e-12);
    NEAR(made.damping, 2 * sqrt(made.stiffness), 1e-12);
    made = ca_spring_from_duration(1, 0.5);
    NEAR(made.damping, sqrt(made.stiffness), 1e-12);
    made = ca_spring_from_duration(1, -0.5);
    CHECK(made.damping > 2 * sqrt(made.stiffness) && made.allows_overdamping);
}

int main(void)
{
    curves();
    runs();
    layers();
    springs();
    return finish("quartzcore_timing");
}
