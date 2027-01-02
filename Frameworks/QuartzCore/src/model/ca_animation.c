// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ca_animation.h"

#include <math.h>

struct ca_value ca_function_apply(enum ca_function function, const struct ca_value *v)
{
    bool three = function == CA_FUNCTION_SCALE || function == CA_FUNCTION_TRANSLATE;
    if (v->type != (three ? CA_VECTOR : CA_NUMBER))
        return CA_NO_VALUE;
    double n = v->number;
    struct ca_vector3 a = v->vector;
    switch (function) {
    case CA_FUNCTION_NONE:
        return *v;
    case CA_FUNCTION_ROTATE_X:
        return ca_transform_value(ca_transform_rotation(n, 1, 0, 0));
    case CA_FUNCTION_ROTATE_Y:
        return ca_transform_value(ca_transform_rotation(n, 0, 1, 0));
    case CA_FUNCTION_ROTATE_Z:
        return ca_transform_value(ca_transform_rotation(n, 0, 0, 1));
    case CA_FUNCTION_SCALE:
        return ca_transform_value(ca_transform_scaling(a.x, a.y, a.z));
    case CA_FUNCTION_SCALE_X:
        return ca_transform_value(ca_transform_scaling(n, 1, 1));
    case CA_FUNCTION_SCALE_Y:
        return ca_transform_value(ca_transform_scaling(1, n, 1));
    case CA_FUNCTION_SCALE_Z:
        return ca_transform_value(ca_transform_scaling(1, 1, n));
    case CA_FUNCTION_TRANSLATE:
        return ca_transform_value(ca_transform_translation(a.x, a.y, a.z));
    case CA_FUNCTION_TRANSLATE_X:
        return ca_transform_value(ca_transform_translation(n, 0, 0));
    case CA_FUNCTION_TRANSLATE_Y:
        return ca_transform_value(ca_transform_translation(0, n, 0));
    case CA_FUNCTION_TRANSLATE_Z:
        return ca_transform_value(ca_transform_translation(0, 0, n));
    }
    return CA_NO_VALUE;
}

// A way between two key values: a straight or curved piece of a path, or a pair of values.
struct way {
    struct ca_value from, to;      // values
    struct ca_value leave, arrive; // values, cubic: the tangents at both ends
    bool curved;                   // values, cubic
    struct ca_point p[4];          // path
    bool path;
};

// Goes through the pieces of a path, or through the pairs of values, in order.
struct walk {
    const struct ca_keyframes *k;
    size_t next;
    struct ca_point here, start;
};

static bool is_cubic(const struct ca_keyframes *k)
{
    return k->calculation == CA_CALCULATION_CUBIC || k->calculation == CA_CALCULATION_CUBIC_PACED;
}

static double number_at(const double *list, size_t i)
{
    return list != NULL ? list[i] : 0;
}

static bool can_curve(enum ca_type type)
{
    return type != CA_NONE && type != CA_TRANSFORM && type != CA_OBJECT;
}

static bool times_fit(const struct ca_keyframes *k, size_t want)
{
    if (k->times == NULL || k->time_count != want || want < 2)
        return false;
    for (size_t i = 1; i < want; i++) {
        if (!(k->times[i] >= k->times[i - 1]))
            return false;
    }
    return true;
}

static bool is_paced(const struct ca_keyframes *k)
{
    return k->calculation == CA_CALCULATION_PACED || k->calculation == CA_CALCULATION_CUBIC_PACED;
}

// How long the way from value i takes, in any unit.
static double lasts(const struct ca_keyframes *k, size_t i)
{
    if (times_fit(k, k->count))
        return k->times[i + 1] - k->times[i];
    return is_paced(k) ? ca_value_distance(&k->values[i], &k->values[i + 1]) : 1;
}

// Kochanek and Bartels' tangents, with their correction for ways that do not last equally long.
// An end goes on as it came.
static struct ca_value tangent(const struct ca_keyframes *k, size_t i, bool leaving)
{
    double t = 1 - number_at(k->tension, i);
    double c = number_at(k->continuity, i) * (leaving ? 1 : -1);
    double b = number_at(k->bias, i);
    size_t before = i > 0 ? i - 1 : 0;
    size_t after = i + 1 < k->count ? i : i - 1;
    struct ca_value in = ca_value_subtract(&k->values[before + 1], &k->values[before]);
    struct ca_value out = ca_value_subtract(&k->values[after + 1], &k->values[after]);
    double here = lasts(k, leaving ? after : before);
    double both = lasts(k, before) + lasts(k, after);
    double even = both > 0 ? 2 * here / both : 1;
    in = ca_value_times(&in, even * t * (1 + c) * (1 + b) / 2);
    out = ca_value_times(&out, even * t * (1 - c) * (1 - b) / 2);
    return ca_value_add(&in, &out);
}

static bool next_way(struct walk *w, struct way *way)
{
    const struct ca_keyframes *k = w->k;
    *way = (struct way){.path = k->path != NULL};
    if (k->path == NULL) {
        if (w->next + 1 >= k->count)
            return false;
        size_t i = w->next++;
        way->from = k->values[i];
        way->to = k->values[i + 1];
        way->curved = is_cubic(k) && way->from.type == way->to.type && can_curve(way->from.type);
        if (way->curved) {
            way->leave = tangent(k, i, true);
            way->arrive = tangent(k, i + 1, false);
        }
        return true;
    }
    while (w->next < k->path_count) {
        const struct ca_path_element *e = &k->path[w->next++];
        struct ca_point a = w->here;
        struct ca_point b = e->points[0];
        struct ca_point c = e->points[1];
        switch (e->kind) {
        case CA_PATH_MOVE:
            w->here = w->start = b;
            continue;
        case CA_PATH_CLOSE:
            // A line back to where the piece began.
            b = w->start;
            if (a.x == b.x && a.y == b.y)
                continue;
            // fallthrough
        case CA_PATH_LINE:
            way->p[0] = a;
            way->p[1] = (struct ca_point){a.x + (b.x - a.x) / 3, a.y + (b.y - a.y) / 3};
            way->p[2] = (struct ca_point){b.x - (b.x - a.x) / 3, b.y - (b.y - a.y) / 3};
            way->p[3] = b;
            break;
        case CA_PATH_QUAD:
            way->p[0] = a;
            way->p[1] = (struct ca_point){a.x + 2 * (b.x - a.x) / 3, a.y + 2 * (b.y - a.y) / 3};
            way->p[2] = (struct ca_point){c.x + 2 * (b.x - c.x) / 3, c.y + 2 * (b.y - c.y) / 3};
            way->p[3] = c;
            break;
        case CA_PATH_CUBIC:
            way->p[0] = a;
            way->p[1] = b;
            way->p[2] = c;
            way->p[3] = e->points[2];
            break;
        }
        w->here = way->p[3];
        return true;
    }
    return false;
}

static struct ca_value way_at(const struct way *w, double t)
{
    double r = 1 - t;
    if (w->path) {
        if (t == 0 || t == 1) {
            struct ca_point end = w->p[t == 0 ? 0 : 3];
            return ca_point_value(end.x, end.y);
        }
        double a = r * r * r;
        double b = 3 * r * r * t;
        double c = 3 * r * t * t;
        double d = t * t * t;
        return ca_point_value(a * w->p[0].x + b * w->p[1].x + c * w->p[2].x + d * w->p[3].x,
                              a * w->p[0].y + b * w->p[1].y + c * w->p[2].y + d * w->p[3].y);
    }
    struct ca_value v = ca_value_mix(&w->from, &w->to, t);
    if (!w->curved || t == 0 || t == 1)
        return v;
    // Hermite's form, as the change from the straight line.
    struct ca_value whole = ca_value_subtract(&w->to, &w->from);
    struct ca_value part = ca_value_times(&whole, t * t * (3 - 2 * t) - t);
    v = ca_value_add(&v, &part);
    part = ca_value_times(&w->leave, t * r * r);
    v = ca_value_add(&v, &part);
    part = ca_value_times(&w->arrive, -t * t * r);
    return ca_value_add(&v, &part);
}

static double way_angle(const struct way *w, double t)
{
    double r = 1 - t;
    double x = 0;
    double y = 0;
    double k[3] = {r * r, 2 * r * t, t * t};
    for (int i = 0; i < 3; i++) {
        x += k[i] * (w->p[i + 1].x - w->p[i].x);
        y += k[i] * (w->p[i + 1].y - w->p[i].y);
    }
    if (x == 0 && y == 0) {
        x = w->p[3].x - w->p[0].x;
        y = w->p[3].y - w->p[0].y;
    }
    return atan2(y, x);
}

static double apart(struct ca_point a, struct ca_point b)
{
    return sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
}

static struct ca_point middle(struct ca_point a, struct ca_point b)
{
    return (struct ca_point){(a.x + b.x) / 2, (a.y + b.y) / 2};
}

struct measure {
    double stop;  // a length, or below 0
    double sum;   // of the parts so far
    double place; // where the stop was met, or below 0
};

// A curve is halved until the way along its control points is hardly longer than the straight one;
// its length is then between the two. These are a Mac's lengths, digit for digit.
static void measure_curve(struct measure *m, const struct ca_point p[4], double from, double wide)
{
    const double even = 0.02;
    double straight = apart(p[0], p[3]);
    double around = apart(p[0], p[1]) + apart(p[1], p[2]) + apart(p[2], p[3]);
    if (around - straight > even * around && wide > 1.0 / 1024) {
        struct ca_point a = middle(p[0], p[1]);
        struct ca_point b = middle(p[1], p[2]);
        struct ca_point c = middle(p[2], p[3]);
        struct ca_point d = middle(a, b);
        struct ca_point e = middle(b, c);
        struct ca_point f = middle(d, e);
        measure_curve(m, (const struct ca_point[4]){p[0], a, d, f}, from, wide / 2);
        if (m->place < 0)
            measure_curve(m, (const struct ca_point[4]){f, e, c, p[3]}, from + wide / 2, wide / 2);
        return;
    }
    double length = (straight + around) / 2;
    if (m->stop >= 0 && m->sum + length >= m->stop)
        m->place = from + (length > 0 ? (m->stop - m->sum) / length : 0) * wide;
    m->sum += length;
}

// The length of a way, or with `stop` not below 0 the place on it that is so far along. Values are
// paced by the straight lines between them, also when they are joined by curves.
static double way_length(const struct way *w, double stop)
{
    if (!w->path) {
        double length = ca_value_distance(&w->from, &w->to);
        return stop < 0 ? length : length > 0 ? stop / length : 0;
    }
    struct measure m = {.stop = stop, .place = -1};
    measure_curve(&m, w->p, 0, 1);
    return stop < 0 ? m.sum : m.place < 0 ? 1 : m.place;
}

static size_t piece_at(double place, size_t count)
{
    if (!(place > 0))
        return 0;
    return place >= (double)count ? count - 1 : (size_t)place;
}

// This near to a key value it is the key value.
static double settle(double inside)
{
    const double near = 0.001;
    return inside < near ? 0 : inside > 1 - near ? 1 : inside;
}

bool ca_keyframes_at(const struct ca_keyframes *k, double progress, struct ca_value *value,
                     double *angle)
{
    struct walk walk = {.k = k};
    struct way way;
    size_t ways = 0;
    double length = 0;
    bool discrete = k->calculation == CA_CALCULATION_DISCRETE;
    *angle = 0;
    while (next_way(&walk, &way)) {
        ways++;
        if (is_paced(k))
            length += way_length(&way, -1);
    }
    // One value alone does nothing.
    if (ways == 0)
        return false;
    bool timed = !discrete && times_fit(k, ways + 1);
    bool paced = is_paced(k) && !timed;

    size_t at = 0;     // which way
    double inside = 0; // where on it
    double along = 0;  // paced: how far on it
    if (discrete) {
        // Each value stands for a while, and of a path the beginning of each of its pieces. The
        // times say when one begins; one more of them, when the last ends.
        size_t stands = k->path != NULL ? ways : ways + 1;
        size_t i = 0;
        if (times_fit(k, stands) || times_fit(k, stands + 1)) {
            while (i + 1 < stands && k->times[i + 1] <= progress)
                i++;
        }
        else {
            i = piece_at(progress * (double)stands, stands);
        }
        at = i < ways ? i : ways - 1;
        inside = i < ways ? 0 : 1;
    }
    else if (paced) {
        along = progress * length;
    }
    else if (timed) {
        while (at + 1 < ways && k->times[at + 1] <= progress)
            at++;
        double wide = k->times[at + 1] - k->times[at];
        inside = wide > 0 ? fmin(fmax((progress - k->times[at]) / wide, 0), 1) : 1;
    }
    else {
        double place = progress * (double)ways;
        at = piece_at(place, ways);
        inside = place - (double)at;
    }

    walk = (struct walk){.k = k};
    for (size_t i = 0; next_way(&walk, &way); i++) {
        if (paced) {
            double own = way_length(&way, -1);
            if (along > own && i + 1 < ways) {
                along -= own;
                continue;
            }
            inside = own > 0 ? way_length(&way, fmin(along, own)) : 1;
        }
        else if (i < at) {
            continue;
        }
        else if (!discrete && k->curves != NULL && i < k->curve_count) {
            inside = ca_curve_at(k->curves[i], inside);
        }
        break;
    }
    if (!way.path)
        inside = settle(inside);
    *value = way_at(&way, inside);
    if (way.path && k->rotates)
        *angle = way_angle(&way, inside) + (k->reversed ? M_PI : 0);
    return true;
}

// The value that changes nothing, for an end that a value function's animation leaves out.
static struct ca_value function_rest(enum ca_function function)
{
    double n = function >= CA_FUNCTION_SCALE && function <= CA_FUNCTION_SCALE_Z ? 1 : 0;
    if (function == CA_FUNCTION_SCALE || function == CA_FUNCTION_TRANSLATE)
        return (struct ca_value){.type = CA_VECTOR, .vector = {n, n, n}};
    return ca_number(n);
}

static void ends_of(const struct ca_animation *a, const struct ca_value *base,
                    struct ca_value *first, struct ca_value *last)
{
    bool from = a->from.type != CA_NONE;
    bool to = a->to.type != CA_NONE;
    bool by = a->by.type != CA_NONE;
    *first = from ? a->from : *base;
    *last = to ? a->to : *base;
    if (from && !to && by)
        *last = ca_value_add(&a->from, &a->by);
    else if (!from && to && by)
        *first = ca_value_subtract(&a->to, &a->by);
    else if (!from && !to && by)
        *last = ca_value_add(base, &a->by);
    else if (!from && !to && a->previous.type != CA_NONE)
        *first = ca_value_get(&a->previous, a->field);
}

static void put(const struct ca_animation *a, double progress, double seconds, double repeat,
                const struct ca_target *target)
{
    struct ca_value whole = target->get(target->context, a->property);
    struct ca_value base = ca_value_get(&whole, a->field);
    if (base.type == CA_NONE)
        return;
    struct ca_value rest = a->function == CA_FUNCTION_NONE ? base : function_rest(a->function);
    struct ca_value value;
    struct ca_value end;
    double angle = 0;
    if (a->kind == CA_ANIMATION_KEYFRAMES) {
        double ignored;
        if (!ca_keyframes_at(&a->keyframes, progress, &value, &angle) ||
            !ca_keyframes_at(&a->keyframes, a->media.autoreverses ? 0 : 1, &end, &ignored))
            return;
    }
    else {
        struct ca_value first;
        struct ca_value last;
        ends_of(a, &rest, &first, &last);
        // How far it is goes through a float on a Mac.
        float way =
            (float)(a->kind == CA_ANIMATION_SPRING ? ca_spring_at(&a->spring, seconds) : progress);
        value = ca_value_mix(&first, &last, (double)way);
        end = a->media.autoreverses ? first : last;
    }
    if (a->cumulative && repeat > 0) {
        end = ca_value_times(&end, repeat);
        value = ca_value_add(&end, &value);
    }
    if (a->function != CA_FUNCTION_NONE)
        value = ca_function_apply(a->function, &value);
    if (a->additive)
        value = ca_value_add(&base, &value);
    if (ca_value_set(&whole, a->field, &value))
        target->set(target->context, a->property, &whole);
    if (a->kind == CA_ANIMATION_KEYFRAMES && a->keyframes.path != NULL && a->keyframes.rotates &&
        target->turn != NULL)
        target->turn(target->context, angle);
}

enum ca_phase ca_animation_apply(const struct ca_animation *animation, double time,
                                 const struct ca_target *target)
{
    struct ca_moment m = ca_media_moment(&animation->media, time);
    if (!m.shown)
        return m.phase;
    bool paced = animation->kind == CA_ANIMATION_KEYFRAMES &&
                 (animation->keyframes.calculation == CA_CALCULATION_PACED ||
                  animation->keyframes.calculation == CA_CALCULATION_CUBIC_PACED);
    double progress =
        animation->has_curve && !paced ? ca_curve_at(animation->curve, m.progress) : m.progress;
    double seconds = progress * animation->media.duration;
    if (animation->kind == CA_ANIMATION_GROUP) {
        for (size_t i = 0; i < animation->child_count; i++)
            ca_animation_apply(animation->children[i], seconds, target);
    }
    else {
        put(animation, progress, seconds, m.repeat, target);
    }
    return m.phase;
}
