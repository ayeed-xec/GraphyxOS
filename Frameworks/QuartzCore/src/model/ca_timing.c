// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ca_timing.h"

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
    if (!(media->speed > 0))
        return INFINITY;
    return active_length(media) / media->speed;
}

struct ca_moment ca_media_moment(const struct ca_media *media, double parent)
{
    struct ca_moment r = {CA_PHASE_ACTIVE, true, 0, 0};
    double elapsed = (parent - media->begin) * media->speed;
    double length = active_length(media);
    if (elapsed < 0) {
        r.phase = CA_PHASE_BEFORE;
        r.shown = (media->fill & CA_FILL_BACKWARDS) != 0;
        elapsed = 0;
    }
    else if (elapsed >= length && media->speed != 0) {
        r.phase = CA_PHASE_AFTER;
        r.shown = (media->fill & CA_FILL_FORWARDS) != 0;
        elapsed = length;
    }
    double unit = unit_of(media);
    if (!(unit > 0)) {
        r.progress = r.phase == CA_PHASE_BEFORE ? 0 : 1;
        return r;
    }
    if (isinf(elapsed))
        return r;
    double place = elapsed + media->offset;
    double whole = floor(place / unit);
    double inside = place - whole * unit;
    // The end belongs to the run that ends there, not to the one that would begin.
    if (inside <= 0 && r.phase == CA_PHASE_AFTER) {
        whole -= 1;
        inside = unit;
    }
    double progress = inside / media->duration;
    if (progress > 1)
        progress = media->autoreverses ? 2 - progress : 1;
    r.progress = progress < 0 ? 0 : progress;
    r.repeat = whole < 0 ? 0 : whole;
    return r;
}

double ca_curve_at(struct ca_curve curve, double x)
{
    if (!(x > 0))
        return 0;
    if (x >= 1)
        return 1;
    if (curve.x1 == curve.y1 && curve.x2 == curve.y2)
        return x;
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
    // Newton's steps, kept inside a bracket that always holds the answer.
    double low = 0;
    double high = 1;
    double s = x;
    for (int i = 0; i < 64; i++) {
        double error = ((ax * s + bx) * s + cx) * s - x;
        if (fabs(error) < 1e-15)
            break;
        if (error < 0)
            low = s;
        else
            high = s;
        double slope = (3 * ax * s + 2 * bx) * s + cx;
        double next = s - error / slope;
        if (!(next > low && next < high))
            next = low + (high - low) / 2;
        if (next == s)
            break;
        s = next;
    }
    return ((ay * s + by) * s + cy) * s;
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

// No swing at or after this time goes farther from the target than this.
static double reach(const struct motion *m, double t)
{
    switch (m->kind) {
    case SWINGS:
        return sqrt(1 + m->b * m->b) * exp(-m->decay * t);
    case CRITICAL: {
        // (1 + |b| t) e^(-decay t) first rises when |b| > decay.
        double b = fabs(m->b);
        double top = b > m->decay ? 1 / m->decay - 1 / b : 0;
        if (t < top)
            t = top;
        return (1 + b * t) * exp(-m->decay * t);
    }
    case SLOW:
        break;
    }
    return fabs(m->c1) * exp(m->r1 * t) + fabs(m->c2) * exp(m->r2 * t);
}

double ca_spring_settling(const struct ca_spring *spring)
{
    // Apple's page for settlingDuration gives 2.85 s for a damping of 5 and a little over 1 s for
    // 15, with the default mass and stiffness. 1/1200 gives both.
    const double near = 1.0 / 1200;
    struct motion m = motion_of(spring);
    if (m.kind == SWINGS && !(m.decay > 0))
        return INFINITY;
    double high = 1;
    while (reach(&m, high) > near) {
        high *= 2;
        if (high > 1e9)
            return INFINITY;
    }
    double low = 0;
    for (int i = 0; i < 80 && low < high; i++) {
        double middle = low + (high - low) / 2;
        if (reach(&m, middle) > near)
            low = middle;
        else
            high = middle;
    }
    return high;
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
