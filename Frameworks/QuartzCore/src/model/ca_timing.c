// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ca_timing.h"

#include <float.h>
#include <math.h>

double ca_media_local(const struct ca_media *media, double parent)
{
    return (parent - media->begin) * media->speed + media->offset;
}

double ca_media_parent(const struct ca_media *media, double local)
{
    if (media->speed == 0)
        return media->begin;
    return (local - media->offset) / media->speed + media->begin;
}

// One run, there and back when it reverses.
static double unit_of(const struct ca_media *media)
{
    return media->autoreverses ? 2 * media->duration : media->duration;
}

static double active_length(const struct ca_media *media)
{
    if (media->repeat_duration > 0)
        return media->repeat_duration;
    return media->repeat_count > 0 ? media->repeat_count * unit_of(media) : unit_of(media);
}

double ca_media_length(const struct ca_media *media)
{
    return media->speed == 0 ? INFINITY : active_length(media) / fabs(media->speed);
}

// What a Mac shows at an end is the value this much before it, in the parent's time.
static const double short_of_end = 1e-6;

struct ca_moment ca_media_moment(const struct ca_media *media, double parent)
{
    struct ca_moment r = {CA_PHASE_ACTIVE, true, 0, 0};
    double elapsed = parent - media->begin;
    double length = ca_media_length(media);
    if (elapsed < 0) {
        r.phase = CA_PHASE_BEFORE;
        r.shown = (media->fill & CA_FILL_BACKWARDS) != 0;
        elapsed = 0;
    }
    else if (elapsed >= length) {
        r.phase = CA_PHASE_AFTER;
        // The end itself is still shown.
        r.shown = elapsed == length || (media->fill & CA_FILL_FORWARDS) != 0;
        elapsed = fmax(length - short_of_end, 0);
    }
    double unit = unit_of(media);
    if (!(unit > 0)) {
        r.progress = r.phase == CA_PHASE_BEFORE ? 0 : 1;
        return r;
    }
    if (isinf(elapsed))
        return r;
    // With a speed below 0 the place goes down from 0 and wraps to the end of a run.
    double place = elapsed * media->speed + media->offset;
    double whole = floor(place / unit);
    double inside = place - whole * unit;
    if (media->autoreverses && inside >= media->duration) {
        inside = fmin(unit - inside, media->duration - short_of_end);
    }
    r.progress = fmin(fmax(inside / media->duration, 0), 1);
    r.repeat = whole < 0 ? 0 : whole;
    return r;
}

double ca_curve_at(struct ca_curve curve, double x)
{
    // Newton's steps from x itself, and no nearer than this: a Mac stops there too, and the values
    // it shows have that error in them (ADR-964).
    const double near = 1e-5;
    double x1 = (double)curve.x1;
    double y1 = (double)curve.y1;
    double x2 = (double)curve.x2;
    double y2 = (double)curve.y2;
    double cx = 3 * x1;
    double bx = 3 * (x2 - x1) - cx;
    double ax = 1 - cx - bx;
    double cy = 3 * y1;
    double by = 3 * (y2 - y1) - cy;
    double ay = 1 - cy - by;
    x = x > 0 ? fmin(x, 1) : 0;
    double s = x;
    bool found = false;
    for (int i = 0; i < 8 && !found; i++) {
        double error = ((ax * s + bx) * s + cx) * s - x;
        double slope = (3 * ax * s + 2 * bx) * s + cx;
        found = fabs(error) < near;
        if (!found && fabs(slope) < 1e-6)
            break;
        if (!found)
            s -= error / slope;
    }
    if (!found) {
        double low = 0;
        double high = 1;
        s = x;
        for (int i = 0; i < 64; i++) {
            double error = ((ax * s + bx) * s + cx) * s - x;
            if (fabs(error) < near)
                break;
            if (error < 0)
                low = s;
            else
                high = s;
            s = low + (high - low) / 2;
        }
    }
    return fmin(fmax(((ay * s + by) * s + cy) * s, 0), 1);
}

// What is left of the way is a * e^(-decay t) * (cos(w t) + b sin(w t)) or its relatives.
struct motion {
    enum { SWINGS, CRITICAL, SLOW } kind;
    double decay; // SWINGS, CRITICAL
    double w;     // SWINGS
    double b;     // SWINGS: of the sine; CRITICAL: of t
    double r1, r2, c1, c2;
};

static struct motion motion_of(const struct ca_spring *s)
{
    double natural = sqrt(s->stiffness / s->mass);
    double decay = s->damping / (2 * s->mass);
    struct motion m = {.kind = CRITICAL, .decay = decay};
    if (decay < natural) {
        m.kind = SWINGS;
        m.w = sqrt(natural * natural - decay * decay);
        m.b = (decay - s->velocity) / m.w;
    }
    else if (decay > natural && s->allows_overdamping) {
        m.kind = SLOW;
        double d = sqrt(decay * decay - natural * natural);
        // The small root from the product of both: the difference would lose its digits.
        m.r2 = -(decay + d);
        m.r1 = natural * natural / m.r2;
        m.c2 = (m.r1 + s->velocity) / (m.r1 - m.r2);
        m.c1 = 1 - m.c2;
    }
    else {
        m.decay = natural;
        m.b = natural - s->velocity;
    }
    return m;
}

double ca_spring_at(const struct ca_spring *spring, double seconds)
{
    if (!(seconds > 0))
        return 0;
    struct motion m = motion_of(spring);
    double left = 0;
    switch (m.kind) {
    case SWINGS:
        left = exp(-m.decay * seconds) * (cos(m.w * seconds) + m.b * sin(m.w * seconds));
        break;
    case CRITICAL:
        left = exp(-m.decay * seconds) * (1 + m.b * seconds);
        break;
    case SLOW:
        left = m.c1 * exp(m.r1 * seconds) + m.c2 * exp(m.r2 * seconds);
        break;
    }
    return 1 - left;
}

double ca_spring_settling(const struct ca_spring *spring)
{
    const double near = 0.001;
    struct motion m = motion_of(spring);
    if (m.kind == SWINGS)
        return m.decay > 0 ? log((1 + fabs(m.b)) / near) / m.decay : (double)FLT_MAX;
    // A Mac looks at every tenth of a second.
    for (double t = 0; t < 1e4; t += 0.1) {
        if (!(fabs(1 - ca_spring_at(spring, t)) >= near) || isinf(spring->damping))
            return t;
    }
    return (double)FLT_MAX;
}

struct ca_spring ca_spring_from_duration(double duration, double bounce)
{
    struct ca_spring s = CA_SPRING_DEFAULT;
    double w = 2 * M_PI / duration;
    s.stiffness = w * w;
    s.damping = bounce >= 0 ? 2 * w * (1 - bounce) : 2 * w / (1 + bounce);
    s.allows_overdamping = bounce < 0;
    return s;
}
