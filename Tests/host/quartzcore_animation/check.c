// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Values, their parts by key path, and what each kind of animation makes of a property. Expected
// numbers are worked out by hand or from the definition of the curve, never from the code.

#include "check.h"
#include "ca_animation.h"

enum { POSITION, OPACITY, TRANSFORM, COLOR, CONTENTS, PROPERTIES, MISSING };

struct layer {
    struct ca_value values[PROPERTIES];
    double angle;
    int sets;
};

static struct ca_value get(void *context, unsigned property)
{
    struct layer *l = context;
    return property < PROPERTIES ? l->values[property] : CA_NO_VALUE;
}

static void set(void *context, unsigned property, const struct ca_value *value)
{
    struct layer *l = context;
    l->values[property] = *value;
    l->sets++;
}

static void turn(void *context, double angle)
{
    ((struct layer *)context)->angle = angle;
}

static struct layer fresh(void)
{
    struct layer l = {.angle = 0};
    l.values[POSITION] = ca_point_value(100, 200);
    l.values[OPACITY] = ca_number(10);
    l.values[TRANSFORM] = ca_transform_value(ca_transform_identity);
    l.values[COLOR] = ca_color_value(1, 0, 0, 1);
    l.values[CONTENTS] = (struct ca_value){.type = CA_OBJECT, .object = &checks};
    return l;
}

static struct layer after(const struct ca_animation *a, double time)
{
    struct layer l = fresh();
    struct ca_target target = {&l, get, set, turn};
    ca_animation_apply(a, time, &target);
    return l;
}

static struct ca_animation basic(unsigned property)
{
    struct ca_animation a = {.property = property, .media = CA_MEDIA_DEFAULT};
    a.media.duration = 4;
    a.media.fill = CA_FILL_BOTH;
    return a;
}

static double opacity_at(const struct ca_animation *a, double time)
{
    return after(a, time).values[OPACITY].number;
}

static void values(void)
{
    struct ca_value a = ca_rect_value(1, 2, 3, 4);
    struct ca_value b = ca_rect_value(3, 6, 9, 12);
    struct ca_value m = ca_value_mix(&a, &b, 0.5);
    struct ca_value want = ca_rect_value(2, 4, 6, 8);
    CHECK(ca_value_equal(&m, &want));
    m = ca_value_mix(&a, &b, 2);
    want = ca_rect_value(5, 10, 15, 20);
    CHECK(ca_value_equal(&m, &want));

    // Each component goes its own way: half way from opaque red to clear blue is a half purple.
    struct ca_value red = ca_color_value(1, 0, 0, 1);
    struct ca_value clear = ca_color_value(0, 0, 1, 0);
    m = ca_value_mix(&red, &clear, 0.5);
    want = ca_color_value(0.5, 0, 0.5, 0.5);
    CHECK(ca_value_equal(&m, &want));
    m = ca_value_mix(&red, &clear, 1);
    CHECK(ca_value_equal(&m, &clear));

    // No way between: the one, then the other.
    struct ca_value x = {.type = CA_OBJECT, .object = &a};
    struct ca_value y = {.type = CA_OBJECT, .object = &b};
    m = ca_value_mix(&x, &y, 0.49);
    CHECK(ca_value_equal(&m, &x));
    m = ca_value_mix(&x, &y, 0.5);
    CHECK(ca_value_equal(&m, &y));
    m = ca_value_mix(&x, &a, 0.25);
    CHECK(ca_value_equal(&m, &x));
    CHECK(!ca_value_equal(&x, &a));
    struct ca_value none = CA_NO_VALUE;
    CHECK(ca_value_equal(&none, &none));

    NEAR(ca_value_distance(&(struct ca_value){.type = CA_POINT, .point = {0, 0}},
                           &(struct ca_value){.type = CA_POINT, .point = {3, 4}}),
         5, 0);

    // Adding and taking away undo each other, for matrices too.
    for (int i = 0; i < 1000; i++) {
        struct ca_transform r =
            ca_transform_rotation(random_in(-3, 3), random_in(-1, 1), random_in(-1, 1), 1);
        struct ca_transform s = ca_transform_scaling(random_in(0.5, 2), random_in(0.5, 2), 1);
        struct ca_value base = ca_transform_value(ca_transform_concat(&r, &s));
        struct ca_value delta = ca_transform_value(
            ca_transform_translation(random_in(-9, 9), random_in(-9, 9), random_in(-9, 9)));
        struct ca_value sum = ca_value_add(&base, &delta);
        struct ca_value back = ca_value_subtract(&sum, &delta);
        for (int k = 0; k < 16; k++)
            NEAR(back.transform.m[k / 4][k % 4], base.transform.m[k / 4][k % 4], 1e-12);
    }
    struct ca_value step = ca_transform_value(ca_transform_translation(1, 2, 3));
    m = ca_value_times(&step, 5);
    want = ca_transform_value(ca_transform_translation(5, 10, 15));
    CHECK(ca_value_equal(&m, &want));
    m = ca_value_times(&step, 0);
    CHECK(ca_transform_is_identity(&m.transform));
}

static void fields(void)
{
    static const struct {
        enum ca_type type;
        const char *name;
        enum ca_type part;
    } good[] = {
        {CA_POINT, "x", CA_NUMBER},
        {CA_SIZE, "height", CA_NUMBER},
        {CA_RECT, "origin", CA_POINT},
        {CA_RECT, "origin.y", CA_NUMBER},
        {CA_RECT, "size", CA_SIZE},
        {CA_RECT, "size.width", CA_NUMBER},
        {CA_TRANSFORM, "rotation", CA_NUMBER},
        {CA_TRANSFORM, "rotation.x", CA_NUMBER},
        {CA_TRANSFORM, "scale.z", CA_NUMBER},
        {CA_TRANSFORM, "translation", CA_SIZE},
        {CA_TRANSFORM, "translation.z", CA_NUMBER},
    };
    enum ca_field f;
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        CHECK(ca_field_find(good[i].type, good[i].name, &f));
        CHECK(ca_field_type(good[i].type, f) == good[i].part);
    }
    CHECK(!ca_field_find(CA_POINT, "width", &f));
    CHECK(!ca_field_find(CA_RECT, "x", &f));
    CHECK(!ca_field_find(CA_TRANSFORM, "rotation.w", &f));
    CHECK(!ca_field_find(CA_NUMBER, "x", &f));

    struct ca_value r = ca_rect_value(1, 2, 3, 4);
    struct ca_value n = ca_number(7);
    CHECK(ca_value_set(&r, CA_FIELD_SIZE_WIDTH, &n));
    struct ca_value want = ca_rect_value(1, 2, 7, 4);
    CHECK(ca_value_equal(&r, &want));
    CHECK(!ca_value_set(&r, CA_FIELD_ORIGIN, &n));
    CHECK(ca_value_equal(&r, &want));
    CHECK(ca_value_get(&r, CA_FIELD_X).type == CA_NONE);

    // Each part of a matrix is read back as it was set, and leaves the others alone.
    static const enum ca_field parts[] = {
        CA_FIELD_ROTATION_X,    CA_FIELD_ROTATION_Y,    CA_FIELD_ROTATION_Z,
        CA_FIELD_SCALE_X,       CA_FIELD_SCALE_Y,       CA_FIELD_SCALE_Z,
        CA_FIELD_TRANSLATION_X, CA_FIELD_TRANSLATION_Y, CA_FIELD_TRANSLATION_Z,
    };
    for (int i = 0; i < 300; i++) {
        struct ca_value t = ca_transform_value(ca_transform_identity);
        double set_to[9];
        for (int k = 0; k < 9; k++) {
            // The turn about y stays under a quarter: past it the same matrix has other angles.
            set_to[k] = k < 3   ? random_in(-1.4, 1.4)
                        : k < 6 ? random_in(0.5, 3)
                                : random_in(-50, 50);
            n = ca_number(set_to[k]);
            CHECK(ca_value_set(&t, parts[k], &n));
        }
        for (int k = 0; k < 9; k++)
            NEAR(ca_value_get(&t, parts[k]).number, set_to[k], 1e-9);
        NEAR(ca_value_get(&t, CA_FIELD_SCALE).number, (set_to[3] + set_to[4] + set_to[5]) / 3,
             1e-9);
    }
    // A flat matrix has no parts to take apart; reading and moving it still work.
    struct ca_value flat = ca_transform_value(ca_transform_scaling(0, 0, 0));
    NEAR(ca_value_get(&flat, CA_FIELD_SCALE_X).number, 0, 0);
    n = ca_number(5);
    CHECK(ca_value_set(&flat, CA_FIELD_TRANSLATION_X, &n));
    NEAR(flat.transform.m[3][0], 5, 0);
    n = ca_number(2);
    CHECK(ca_value_set(&flat, CA_FIELD_SCALE, &n));
    NEAR(flat.transform.m[0][0], 2, 0);
}

static void ends(void)
{
    // The seven ways to give from, to and by; the property is 10, and was 2.
    static const struct {
        int given; // 1 from, 2 to, 4 by
        double first, last;
    } rows[] = {
        {1 | 2, 20, 40}, {1 | 4, 20, 26}, {4 | 2, 34, 40}, {1, 20, 10},
        {2, 10, 40},     {4, 10, 16},     {0, 2, 10},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        struct ca_animation a = basic(OPACITY);
        if (rows[i].given & 1)
            a.from = ca_number(20);
        if (rows[i].given & 2)
            a.to = ca_number(40);
        if (rows[i].given & 4)
            a.by = ca_number(6);
        a.previous = ca_number(2);
        NEAR(opacity_at(&a, 0), rows[i].first, 0);
        NEAR(opacity_at(&a, 1), rows[i].first + (rows[i].last - rows[i].first) / 4, 1e-15);
        // The end is a microsecond short of the 4 seconds, as a float.
        NEAR(opacity_at(&a, 9),
             rows[i].first + (rows[i].last - rows[i].first) * (double)(float)(1 - 0.25e-6), 1e-14);
    }

    struct ca_animation a = basic(OPACITY);
    a.from = ca_number(20);
    a.to = ca_number(40);
    a.media.fill = CA_FILL_REMOVED;
    NEAR(opacity_at(&a, -1), 10, 0);
    NEAR(opacity_at(&a, 5), 10, 0);
    a.additive = true;
    NEAR(opacity_at(&a, 2), 40, 0);
    a.additive = false;
    a.cumulative = true;
    a.media.repeat_count = 3;
    NEAR(opacity_at(&a, 2), 30, 0);
    NEAR(opacity_at(&a, 6), 70, 0);
    NEAR(opacity_at(&a, 10), 110, 0);
    a = basic(MISSING);
    a.to = ca_number(1);
    CHECK(after(&a, 2).sets == 0);

    // A part of a property leaves the rest as it is.
    a = basic(POSITION);
    a.field = CA_FIELD_X;
    a.to = ca_number(300);
    struct layer l = after(&a, 2);
    NEAR(l.values[POSITION].point.x, 200, 0);
    NEAR(l.values[POSITION].point.y, 200, 0);
    // A value of the wrong type changes nothing.
    a.field = CA_FIELD_WHOLE;
    l = after(&a, 9);
    NEAR(l.values[POSITION].point.x, 100, 0);
}

static void functions(void)
{
    struct ca_animation a = basic(TRANSFORM);
    a.function = CA_FUNCTION_ROTATE_Z;
    a.from = ca_number(0);
    a.to = ca_number(2 * M_PI);
    // Half of a whole turn: between the two matrices, which are equal, there would be none.
    struct ca_transform t = after(&a, 2).values[TRANSFORM].transform;
    NEAR(t.m[0][0], -1, 1e-15);
    NEAR(t.m[1][1], -1, 1e-15);
    t = after(&a, 1).values[TRANSFORM].transform;
    NEAR(t.m[0][1], 1, 1e-15);

    a.function = CA_FUNCTION_SCALE;
    a.from = (struct ca_value){.type = CA_VECTOR, .vector = {3, 5, 7}};
    a.to = CA_NO_VALUE;
    t = after(&a, 2).values[TRANSFORM].transform;
    NEAR(t.m[0][0], 2, 0);
    NEAR(t.m[1][1], 3, 0);
    NEAR(t.m[2][2], 4, 0);
    struct ca_value n = ca_number(1);
    CHECK(ca_function_apply(CA_FUNCTION_TRANSLATE, &n).type == CA_NONE);
    for (enum ca_function f = CA_FUNCTION_ROTATE_X; f <= CA_FUNCTION_TRANSLATE_Z; f++) {
        bool three = f == CA_FUNCTION_SCALE || f == CA_FUNCTION_TRANSLATE;
        CHECK((ca_function_apply(f, &n).type == CA_TRANSFORM) == !three);
    }
}

static double keyed(const struct ca_keyframes *k, double progress)
{
    struct ca_value v = CA_NO_VALUE;
    double angle;
    CHECK(ca_keyframes_at(k, progress, &v, &angle));
    return v.type == CA_NUMBER ? v.number : NAN;
}

static void keyframes(void)
{
    const struct ca_value v[] = {ca_number(0), ca_number(10), ca_number(40)};
    struct ca_keyframes k = {.values = v, .count = 3};
    NEAR(keyed(&k, 0), 0, 0);
    NEAR(keyed(&k, 0.25), 5, 0);
    NEAR(keyed(&k, 0.5), 10, 0);
    NEAR(keyed(&k, 0.75), 25, 0);
    NEAR(keyed(&k, 1), 40, 0);

    const double times[] = {0, 0.8, 1};
    k.times = times;
    k.time_count = 3;
    NEAR(keyed(&k, 0.4), 5, 1e-15);
    NEAR(keyed(&k, 0.9), 25, 1e-14);
    // Times need not reach the ends, where the first and the last value stay.
    const double late[] = {0.25, 0.5, 0.75};
    k.times = late;
    NEAR(keyed(&k, 0.125), 0, 0);
    NEAR(keyed(&k, 0.375), 5, 0);
    NEAR(keyed(&k, 0.625), 25, 0);
    NEAR(keyed(&k, 0.875), 40, 0);
    const double wrong[] = {0.5, 0.25, 1};
    k.times = wrong;
    NEAR(keyed(&k, 0.25), 5, 0);
    k.times = times;
    k.time_count = 2;
    NEAR(keyed(&k, 0.25), 5, 0);
    k.times = NULL;

    const struct ca_curve curves[] = {CA_CURVE_LINEAR, CA_CURVE_EASE_IN};
    k.curves = curves;
    k.curve_count = 2;
    NEAR(keyed(&k, 0.25), 5, 1e-4);
    NEAR(keyed(&k, 0.75), 10 + 30 * ca_curve_at(CA_CURVE_EASE_IN, 0.5), 1e-12);
    k.curves = NULL;

    // Discrete: each value stands for a while, from its own time if there are times.
    k.calculation = CA_CALCULATION_DISCRETE;
    NEAR(keyed(&k, 0.33), 0, 0);
    NEAR(keyed(&k, 0.34), 10, 0);
    NEAR(keyed(&k, 0.67), 40, 0);
    NEAR(keyed(&k, 1), 40, 0);
    const double stands[] = {0, 0.1, 0.9, 1};
    k.times = stands;
    k.time_count = 4;
    NEAR(keyed(&k, 0.05), 0, 0);
    NEAR(keyed(&k, 0.5), 10, 0);
    NEAR(keyed(&k, 0.95), 40, 0);
    k.time_count = 3;
    NEAR(keyed(&k, 0.05), 0, 0);
    NEAR(keyed(&k, 0.5), 10, 0);
    NEAR(keyed(&k, 0.95), 40, 0);
    k.times = NULL;

    // An even pace: 40 long, so 10 is reached after a quarter.
    k.calculation = CA_CALCULATION_PACED;
    for (int i = 0; i <= 100; i++)
        NEAR(keyed(&k, i / 100.0), 40 * i / 100.0, 1e-13);
    // Times go before the pace.
    k.times = times;
    k.time_count = 3;
    NEAR(keyed(&k, 0.4), 5, 1e-15);
    k.times = NULL;

    // Catmull-Rom through 0, 1, 2, 3 is the straight line, its ends too.
    const struct ca_value line[] = {ca_number(0), ca_number(1), ca_number(2), ca_number(3)};
    k = (struct ca_keyframes){.values = line, .count = 4, .calculation = CA_CALCULATION_CUBIC};
    for (int i = 0; i <= 30; i++)
        NEAR(keyed(&k, i / 30.0), i / 10.0, 1e-14);
    // A way that lasts twice as long as the next has 4/3 of the tangent at its end, and the next
    // 2/3 at its start. From 0 to 1 that is 1 at the start and 4/3 at the end.
    const double uneven[] = {0, 0.5, 0.75, 1};
    k.times = uneven;
    k.time_count = 4;
    NEAR(keyed(&k, 0.25), 0.5 + (1 - 4 / 3.0) / 8, 1e-14);
    NEAR(keyed(&k, 0.625), 1.5 + (2 / 3.0 - 1) / 8, 1e-14);
    k.times = NULL;
    // With full tension there are no tangents.
    const double tight[] = {1, 1, 1, 1};
    k.tension = tight;
    NEAR(keyed(&k, 1 / 12.0), 0.25 * 0.25 * 2.5, 1e-14);
    k.tension = NULL;
    // Bias 1/2 and continuity 1/4 at the middle value of 0, 1, 3. The tangents there are
    // 1.5 * 0.75 / 2 * 1 + 0.5 * 1.25 / 2 * 2 on the way in and
    // 1.5 * 1.25 / 2 * 1 + 0.5 * 0.75 / 2 * 2 on the way out; those of the ends are 1 and 2.
    const struct ca_value bent[] = {ca_number(0), ca_number(1), ca_number(3)};
    const double bias[] = {0, 0.5, 0};
    const double continuity[] = {0, 0.25, 0};
    struct ca_keyframes kb = {.values = bent,
                              .count = 3,
                              .calculation = CA_CALCULATION_CUBIC,
                              .bias = bias,
                              .continuity = continuity};
    NEAR(keyed(&kb, 0.25), 0.5 + (1 - 1.1875) / 8, 1e-15);
    NEAR(keyed(&kb, 0.75), 2 + (1.3125 - 2) / 8, 1e-15);
    k.calculation = CA_CALCULATION_CUBIC_PACED;
    double last = 0;
    for (int i = 1; i <= 100; i++) {
        double now = keyed(&k, i / 100.0);
        NEAR(now - last, 0.03, 1e-3);
        last = now;
    }
    NEAR(last, 3, 0);

    // So near to a key value it is the value.
    k = (struct ca_keyframes){.values = v, .count = 3};
    NEAR(keyed(&k, 0.9999995), 40, 0);
    NEAR(keyed(&k, 0.49), 9.8, 1e-14);

    // One value alone does nothing.
    k = (struct ca_keyframes){.values = v, .count = 1};
    struct ca_value out;
    double angle;
    CHECK(!ca_keyframes_at(&k, 0.7, &out, &angle));
    k.count = 0;
    CHECK(!ca_keyframes_at(&k, 0.5, &out, &angle));
}

static void paths(void)
{
    const struct ca_path_element p[] = {
        {CA_PATH_MOVE, {{0, 0}}},
        {CA_PATH_LINE, {{30, 0}}},
        {CA_PATH_LINE, {{30, 10}}},
    };
    struct ca_animation a = basic(POSITION);
    a.kind = CA_ANIMATION_KEYFRAMES;
    a.keyframes = (struct ca_keyframes){.path = p, .path_count = 3, .rotates = true};
    struct layer l = after(&a, 1);
    NEAR(l.values[POSITION].point.x, 15, 1e-13);
    NEAR(l.angle, 0, 0);
    l = after(&a, 3);
    NEAR(l.values[POSITION].point.x, 30, 1e-13);
    NEAR(l.values[POSITION].point.y, 5, 1e-13);
    NEAR(l.angle, M_PI / 2, 1e-15);
    a.keyframes.reversed = true;
    NEAR(after(&a, 3).angle, 3 * M_PI / 2, 1e-15);
    a.keyframes.calculation = CA_CALCULATION_PACED;
    l = after(&a, 2);
    NEAR(l.values[POSITION].point.x, 20, 1e-12);

    // A quarter of a circle, closed: two ways, and the curve's middle is on the circle.
    const double c = 0.5522847498307936;
    const struct ca_path_element round[] = {
        {CA_PATH_MOVE, {{1, 0}}},
        {CA_PATH_CUBIC, {{1, c}, {c, 1}, {0, 1}}},
        {CA_PATH_CLOSE, {{0, 0}}},
    };
    struct ca_keyframes k = {.path = round, .path_count = 3, .rotates = true};
    struct ca_value v;
    double angle;
    CHECK(ca_keyframes_at(&k, 0.25, &v, &angle));
    NEAR(v.point.x, sqrt(0.5), 1e-12);
    NEAR(v.point.y, sqrt(0.5), 1e-12);
    NEAR(angle, 3 * M_PI / 4, 1e-12);
    CHECK(ca_keyframes_at(&k, 1, &v, &angle));
    NEAR(v.point.x, 1, 0);
    NEAR(v.point.y, 0, 0);

    const struct ca_path_element quad[] = {
        {CA_PATH_MOVE, {{0, 0}}},
        {CA_PATH_QUAD, {{1, 2}, {2, 0}}},
    };
    k = (struct ca_keyframes){.path = quad, .path_count = 2};
    CHECK(ca_keyframes_at(&k, 0.5, &v, &angle));
    NEAR(v.point.x, 1, 1e-15);
    NEAR(v.point.y, 1, 1e-15);
    // Discrete, each piece of a path stands for its beginning.
    k = (struct ca_keyframes){.path = p, .path_count = 3, .calculation = CA_CALCULATION_DISCRETE};
    CHECK(ca_keyframes_at(&k, 0.4, &v, &angle) && v.point.x == 0);
    CHECK(ca_keyframes_at(&k, 1, &v, &angle) && v.point.x == 30 && v.point.y == 0);
    k.path_count = 1;
    CHECK(!ca_keyframes_at(&k, 0.5, &v, &angle));
    k.path_count = 0;
    CHECK(!ca_keyframes_at(&k, 0.5, &v, &angle));
}

static void springs_and_groups(void)
{
    struct ca_animation s = basic(OPACITY);
    s.kind = CA_ANIMATION_SPRING;
    s.spring = CA_SPRING_DEFAULT;
    s.from = ca_number(0);
    s.to = ca_number(1);
    for (int i = 0; i < 40; i++)
        NEAR(opacity_at(&s, i / 10.0), (double)(float)ca_spring_at(&s.spring, i / 10.0), 1e-7);

    struct ca_animation fade = basic(OPACITY);
    fade.from = ca_number(0);
    fade.to = ca_number(8);
    struct ca_animation move = basic(POSITION);
    move.from = ca_point_value(0, 0);
    move.to = ca_point_value(4, 4);
    move.media.begin = 1;
    const struct ca_animation *children[] = {&fade, &move};
    struct ca_animation group = basic(0);
    group.kind = CA_ANIMATION_GROUP;
    group.children = children;
    group.child_count = 2;
    group.media.duration = 3; // cuts both
    group.media.begin = 10;
    struct layer l = after(&group, 12);
    NEAR(l.values[OPACITY].number, 4, 0);
    NEAR(l.values[POSITION].point.x, 1, 0);
    // It ends a microsecond early, and its members with it.
    l = after(&group, 20);
    NEAR(l.values[OPACITY].number, 6 - 2e-6, 5e-7);
    NEAR(l.values[POSITION].point.x, 2 - 1e-6, 5e-7);
    group.media.speed = 2;
    l = after(&group, 11);
    NEAR(l.values[OPACITY].number, 4, 0);
}

int main(void)
{
    values();
    fields();
    ends();
    functions();
    keyframes();
    paths();
    springs_and_groups();
    return finish("quartzcore_animation");
}
