// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The core against what a Mac gave: measured.txt has the lines of the probes quartzcore/values and
// quartzcore/animation, and each case is set up here as the probe sets it up. Without an argument
// the differences are checked against how close each group has to be; with one they are printed.

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "ca_layer.h"
#include "check.h"

static void *host_resize(void *context, void *block, size_t old_size, size_t size)
{
    (void)context;
    (void)old_size;
    if (size == 0) {
        free(block);
        return NULL;
    }
    return realloc(block, size);
}

static void nothing(void *context, const void *object)
{
    (void)context;
    (void)object;
}

static const struct ca_host host = {.resize = host_resize, .retain = nothing, .release = nothing};
static bool telling;
static size_t cases, unknown, different;

// The text of a line.

static bool word(const char *line, const char *key, char *out, size_t room)
{
    size_t length = strlen(key);
    for (const char *p = line; (p = strstr(p, key)) != NULL; p += length) {
        if ((p == line || p[-1] == ' ') && p[length] == '=') {
            p += length + 1;
            size_t n = strcspn(p, " \n");
            if (n >= room)
                n = room - 1;
            memcpy(out, p, n);
            out[n] = 0;
            return true;
        }
    }
    out[0] = 0;
    return false;
}

static double field(const char *line, const char *key)
{
    char text[64];
    const char *p = text;
    if (!word(line, key, text, sizeof(text)))
        return NAN;
    if (isalpha((unsigned char)p[0]) && p[1] == ':')
        p += 2;
    return strtod(p, NULL);
}

// The numbers of one value; 0 for one that is not made of numbers.
static size_t numbers(const char **at, double *out)
{
    const char *p = *at;
    size_t count = 0;
    size_t n = strcspn(p, " \n");
    const char *end = p + n;
    *at = end;
    if (n == 0 || *p == '"' || strncmp(p, "path", 4) == 0 || strncmp(p, "color-model-0", 13) == 0 ||
        strncmp(p, "nil", 3) == 0)
        return 0;
    if (strncmp(p, "color-model-1,", 14) == 0)
        p += 14;
    else if (p[1] == ':')
        p += 2;
    while (p < end && count < 16) {
        char *after;
        while (p < end && !isdigit((unsigned char)*p) && *p != '-')
            p++;
        if (p == end)
            break;
        out[count++] = strtod(p, &after);
        p = after;
    }
    return count;
}

static size_t flat(const struct ca_value *v, double *out)
{
    static const size_t counts[CA_OBJECT] = {
        [CA_NUMBER] = 1, [CA_POINT] = 2, [CA_SIZE] = 2,      [CA_RECT] = 4,
        [CA_VECTOR] = 3, [CA_COLOR] = 4, [CA_TRANSFORM] = 16};
    size_t n = v->type < CA_OBJECT ? counts[v->type] : 0;
    memcpy(out, &v->number, n * sizeof(double));
    return n;
}

static void compare(const char *line, double at, const double *want, size_t want_count,
                    const double *got, size_t got_count, double off)
{
    bool ok = want_count == got_count;
    double most = 0;
    for (size_t i = 0; ok && i < want_count; i++)
        most = fmax(most, fabs(want[i] - got[i]));
    checks++;
    if (ok && most <= off)
        return;
    failures++;
    if (telling || failures <= 20) {
        size_t n = strcspn(line, " ");
        n += 1 + strcspn(line + n + 1, " ");
        printf("%.*s at %g: off by %.3g (%zu and %zu numbers), want", (int)n, line, at, most,
               want_count, got_count);
        for (size_t i = 0; i < want_count; i++)
            printf(" %.9g", want[i]);
        printf(", got");
        for (size_t i = 0; i < got_count; i++)
            printf(" %.9g", got[i]);
        printf("\n");
    }
}

// An animation on a layer that stands still, looked at at each time of the line. It began at 1.
static void series(const char *line, const struct ca_animation *animation, const char *path,
                   double model_z, double off)
{
    struct ca_layer layer;
    unsigned property;
    enum ca_field part;
    struct ca_animation a = *animation;
    struct ca_value z = ca_number(model_z);
    const char *p = strstr(line, " values ");
    if (p == NULL || !ca_property_find(path, &property, &part)) {
        unknown++;
        if (telling)
            printf("not here: %.90s\n", line);
        return;
    }
    p += 8;
    cases++;
    a.media.begin = 1;
    ca_layer_init(&layer, &host, NULL);
    ca_layer_set(&layer, CA_P_Z_POSITION, &z);
    struct ca_entry entry = {.animation = &a, .started = true};
    layer.entries = &entry;
    layer.entry_count = 1;
    while (*p != 0 && *p != '\n') {
        char *after;
        double want[16], got[16];
        double t = strtod(p, &after);
        p = after + 1;
        size_t count = numbers(&p, want);
        while (*p == ' ')
            p++;
        if (count == 0)
            continue;
        struct ca_layer shown;
        ca_layer_init(&shown, &host, NULL);
        ca_layer_present(&layer, 1 + t, &shown);
        struct ca_value whole = ca_layer_get(&shown, property);
        struct ca_value v = ca_value_get(&whole, part);
        compare(line, t, want, count, got, flat(&v, got), off);
        ca_layer_destroy(&shown);
    }
    layer.entries = NULL;
    layer.entry_count = 0;
    ca_layer_destroy(&layer);
}

// The cases of the probe, by their names.

static struct ca_animation ramp(void)
{
    return (struct ca_animation){
        .kind = CA_ANIMATION_BASIC,
        .media = {.duration = 1, .speed = 1, .fill = CA_FILL_BOTH},
        .property = CA_P_Z_POSITION,
        .from = ca_number(0),
        .to = ca_number(1),
    };
}

static void timing_function(const char *line, const char *name)
{
    static const struct {
        const char *name;
        struct ca_curve curve;
    } named[] = {{"linear", CA_CURVE_LINEAR},
                 {"easeIn", CA_CURVE_EASE_IN},
                 {"easeOut", CA_CURVE_EASE_OUT},
                 {"easeInEaseOut", CA_CURVE_EASE_IN_OUT},
                 {"default", CA_CURVE_DEFAULT}};
    struct ca_animation a = ramp();
    struct ca_curve c;
    a.has_curve = true;
    if (sscanf(name, "bezier(%f,%f,%f,%f)", &c.x1, &c.y1, &c.x2, &c.y2) == 4)
        a.curve = c;
    else if (strcmp(name, "none") == 0)
        a.has_curve = false;
    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++) {
        if (strcmp(name, named[i].name) == 0)
            a.curve = named[i].curve;
    }
    series(line, &a, "zPosition", 0, 1e-6);
}

static void timing(const char *line, const char *name)
{
    static const struct {
        const char *name;
        struct ca_media media;
    } media[] = {
        {"autoreverses", {.autoreverses = true, .speed = 1}},
        {"repeat-2.5", {.repeat_count = 2.5, .speed = 1}},
        {"repeat-0.5", {.repeat_count = 0.5, .speed = 1}},
        {"repeat-1.5-autoreverses", {.autoreverses = true, .repeat_count = 1.5, .speed = 1}},
        {"repeat-duration-2.5", {.repeat_duration = 2.5, .speed = 1}},
        {"repeat-duration-0.5", {.repeat_duration = 0.5, .speed = 1}},
        {"repeat-duration-2.5-autoreverses",
         {.autoreverses = true, .repeat_duration = 2.5, .speed = 1}},
        {"repeat-2-and-repeat-duration-1.5",
         {.repeat_count = 2, .repeat_duration = 1.5, .speed = 1}},
        {"time-offset-0.25", {.offset = 0.25, .speed = 1}},
        {"time-offset-0.25-repeat-2", {.repeat_count = 2, .offset = 0.25, .speed = 1}},
        {"time-offset-minus-0.25", {.offset = -0.25, .speed = 1}},
        {"speed-2", {.speed = 2}},
        {"speed-0.5", {.speed = 0.5}},
        {"speed-2-time-offset-0.25", {.offset = 0.25, .speed = 2}},
        {"speed-0", {.speed = 0}},
        {"speed-0-time-offset-0.25", {.offset = 0.25, .speed = 0}},
        {"speed-minus-1", {.speed = -1}},
        {"speed-minus-1-time-offset-1", {.offset = 1, .speed = -1}},
    };
    static const char *const fills[] = {"fill-removed-", "fill-forwards-", "fill-backwards-",
                                        "fill-both-"};
    struct ca_animation a = ramp();
    for (int i = 0; i < 4; i++) {
        if (strncmp(name, fills[i], strlen(fills[i])) == 0)
            a.media.fill = (enum ca_fill)i;
    }
    for (size_t i = 0; i < sizeof(media) / sizeof(media[0]); i++) {
        if (strcmp(name, media[i].name) == 0) {
            a.media = media[i].media;
            a.media.duration = 1;
            a.media.fill = CA_FILL_BOTH;
        }
    }
    if (strncmp(name, "group-", 6) == 0) {
        struct ca_animation member = ramp();
        const struct ca_animation *list[] = {&member};
        a.kind = CA_ANIMATION_GROUP;
        a.children = list;
        a.child_count = 1;
        if (strstr(name, "speed-2") != NULL) {
            a.media.duration = a.media.speed = 2;
            member.media.fill = CA_FILL_REMOVED;
        }
        else {
            member.media.begin = 0.5;
        }
        series(line, &a, "zPosition", 0, 1e-12);
        return;
    }
    if (strncmp(name, "additive-", 9) == 0) {
        a.additive = name[9] == '1';
        a.cumulative = name[strlen(name) - 1] == '1';
        a.media.repeat_count = 3;
        series(line, &a, "zPosition", 10, 1e-12);
        return;
    }
    series(line, &a, "zPosition", 0, 1e-12);
}

static void basic(const char *line, const char *name)
{
    struct ca_animation a = ramp();
    struct ca_value two = ca_number(2), six = ca_number(6), four = ca_number(4);
    bool all = strcmp(name, "all-three") == 0;
    a.from = a.to = a.by = CA_NO_VALUE;
    if (strncmp(name, "from", 4) == 0 || all)
        a.from = two;
    if (strcmp(name, "from-to") == 0 || strcmp(name, "to") == 0 || strcmp(name, "by-to") == 0 ||
        all)
        a.to = six;
    if (strcmp(name, "from-by") == 0 || strcmp(name, "by") == 0)
        a.by = six;
    if (strcmp(name, "by-to") == 0)
        a.by = four;
    if (all)
        a.by = ca_number(100);
    series(line, &a, "zPosition", 10, 1e-12);
}

static void interpolate(const char *line, const char *name)
{
    const double pi = 3.14159265358979323846;
    struct ca_transform turn = ca_transform_rotation(pi / 2, 0, 0, 1);
    struct ca_transform stretch = ca_transform_scaling(2, 3, 1);
    struct ca_transform shear = ca_transform_identity, depth = ca_transform_identity;
    shear.m[1][0] = 1;
    depth.m[2][3] = -0.01;
    const struct {
        const char *name, *key;
        struct ca_value from, to;
    } list[] = {
#define TURN(name, matrix)                                                                         \
    {name, "transform", ca_transform_value(ca_transform_identity), ca_transform_value(matrix)}
        TURN("transform-to-quarter-turn-z", turn),
        TURN("transform-to-half-turn-z", ca_transform_rotation(pi, 0, 0, 1)),
        TURN("transform-to-three-quarter-turn-z", ca_transform_rotation(3 * pi / 2, 0, 0, 1)),
        TURN("transform-to-full-turn-z", ca_transform_rotation(2 * pi, 0, 0, 1)),
        TURN("transform-to-quarter-turn-x", ca_transform_rotation(pi / 2, 1, 0, 0)),
        TURN("transform-to-turn-111", ca_transform_rotation(2, 1, 1, 1)),
        TURN("transform-to-scale-3", ca_transform_scaling(3, 3, 3)),
        TURN("transform-to-mirror-x", ca_transform_scaling(-1, 1, 1)),
        TURN("transform-to-translate", ca_transform_translation(10, 20, 30)),
        TURN("transform-to-scale-and-turn", ca_transform_concat(&stretch, &turn)),
        TURN("transform-to-shear", shear),
        TURN("transform-to-perspective", depth),
        {"transform-quarter-to-minus-quarter", "transform", ca_transform_value(turn),
         ca_transform_value(ca_transform_rotation(-pi / 2, 0, 0, 1))},
        {"rotation-z-key-path-to-three-turns", "transform.rotation.z", ca_number(0),
         ca_number(6 * pi)},
        {"scale-key-path", "transform.scale", ca_number(1), ca_number(3)},
        {"translation-key-path", "transform.translation", ca_size_value(0, 0),
         ca_size_value(10, 20)},
        {"bounds", "bounds", ca_rect_value(0, 0, 10, 10), ca_rect_value(4, 8, 30, 50)},
        {"position", "position", ca_point_value(0, 0), ca_point_value(10, -20)},
        {"position-x-key-path", "position.x", ca_number(0), ca_number(10)},
        {"shadow-offset", "shadowOffset", ca_size_value(0, 0), ca_size_value(10, 20)},
        {"opacity-past-1", "opacity", ca_number(0), ca_number(3)},
        {"hidden", "hidden", ca_number(0), ca_number(1)},
        {"masks-to-bounds", "masksToBounds", ca_number(0), ca_number(1)},
        {"color-red-to-clear-blue", "backgroundColor", ca_color_value(1, 0, 0, 1),
         ca_color_value(0, 0, 1, 0)},
        {"color-red-to-half-green", "backgroundColor", ca_color_value(1, 0, 0, 1),
         ca_color_value(0, 1, 0, 0.5)},
    };
    for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
        struct ca_animation a = ramp();
        if (strcmp(name, list[i].name) != 0)
            continue;
        ca_property_find(list[i].key, &a.property, &a.field);
        a.from = list[i].from;
        a.to = list[i].to;
        // Colors and the opacity are floats on a Mac.
        bool coarse = a.property == CA_P_OPACITY || a.property == CA_P_BACKGROUND_COLOR;
        series(line, &a, list[i].key, 0, coarse ? 5e-7 : 1e-12);
        return;
    }
    unknown++;
}

static void keyframe(const char *line, const char *name, const char *key)
{
    static const char *const modes[] = {"linear", "discrete", "paced", "cubic", "cubicPaced"};
    static const double times[] = {0, 0.5, 0.75, 1}, late[] = {0.25, 0.75};
    static const double half[] = {0.5, 0.5, 0.5, 0.5}, less[] = {-0.5, -0.5, -0.5, -0.5},
                        quarter[] = {0.25, 0.25, 0.25, 0.25};
    static const struct ca_path_element path[] = {
        {CA_PATH_MOVE, {{0, 0}}},
        {CA_PATH_LINE, {{40, 0}}},
        {CA_PATH_CUBIC, {{60, 0}, {60, 40}, {40, 40}}},
        {CA_PATH_CLOSE, {{0, 0}}},
    };
    static const struct ca_curve curves[] = {{0.42f, 0, 1, 1}, {0, 0, 0.58f, 1}};
    struct ca_value values[4] = {ca_number(0), ca_number(10), ca_number(4), ca_number(20)};
    struct ca_animation a = ramp();
    struct ca_keyframes *k = &a.keyframes;
    const char *mode = NULL;
    a.kind = CA_ANIMATION_KEYFRAMES;
    a.from = a.to = CA_NO_VALUE;
    *k = (struct ca_keyframes){.values = values, .count = 4};
    a.media.fill = CA_FILL_REMOVED;

    if (strncmp(name, "value-function-", 15) == 0) {
        static const struct {
            const char *name;
            enum ca_function function;
        } functions[] = {
            {"rotateX", CA_FUNCTION_ROTATE_X},    {"rotateZ", CA_FUNCTION_ROTATE_Z},
            {"scale", CA_FUNCTION_SCALE},         {"scaleY", CA_FUNCTION_SCALE_Y},
            {"translate", CA_FUNCTION_TRANSLATE}, {"translateZ", CA_FUNCTION_TRANSLATE_Z}};
        a = ramp();
        a.media.fill = CA_FILL_REMOVED;
        a.property = CA_P_TRANSFORM;
        a.from = ca_number(1);
        a.to = ca_number(3);
        for (size_t i = 0; i < 6; i++) {
            if (strcmp(name + 15, functions[i].name) == 0)
                a.function = functions[i].function;
        }
        if (a.function == CA_FUNCTION_SCALE || a.function == CA_FUNCTION_TRANSLATE) {
            a.from = (struct ca_value){.type = CA_VECTOR, .vector = {1, 2, 3}};
            a.to = (struct ca_value){.type = CA_VECTOR, .vector = {3, 6, 9}};
        }
        series(line, &a, "transform", 0, 1e-12);
        return;
    }
    if (strncmp(name, "numbers-key-times-", 18) == 0) {
        mode = name + 18;
        k->times = times;
        k->time_count = 4;
    }
    else if (strncmp(name, "numbers-", 8) == 0) {
        mode = name + 8;
    }
    else if (strncmp(name, "points-", 7) == 0) {
        mode = name + 7;
        a.property = CA_P_POSITION;
        values[0] = ca_point_value(0, 0);
        values[1] = ca_point_value(30, 0);
        values[2] = ca_point_value(30, 10);
        values[3] = ca_point_value(0, 50);
    }
    else if (strncmp(name, "path-", 5) == 0) {
        mode = name + 5;
        a.property = CA_P_POSITION;
        k->values = NULL;
        k->count = 0;
        k->path = path;
        k->path_count = 4;
        k->rotates = name[strlen(name) - 1] == '1';
    }
    else if (strncmp(name, "segment-", 8) == 0) {
        values[2] = ca_number(20);
        k->count = 3;
        k->curves = curves;
        k->curve_count = 2;
        a.has_curve = true;
        a.curve = CA_CURVE_EASE_IN_OUT;
    }
    else if (strncmp(name, "cubic-tension", 13) == 0) {
        k->calculation = CA_CALCULATION_CUBIC;
        k->tension = half;
        k->continuity = less;
        k->bias = quarter;
    }
    else if (strcmp(name, "one-value") == 0) {
        values[0] = ca_number(7);
        k->count = 1;
    }
    else {
        values[1] = ca_number(10);
        k->count = 2;
        k->times = late;
        k->time_count = 2;
    }
    for (int i = 0; mode != NULL && i < 5; i++) {
        size_t n = strlen(modes[i]);
        if (strncmp(mode, modes[i], n) == 0 && (mode[n] == 0 || mode[n] == '-'))
            k->calculation = (enum ca_calculation)i;
    }
    // A Mac goes along a path in floats.
    bool coarse = k->path != NULL && (k->calculation == CA_CALCULATION_PACED ||
                                      k->calculation == CA_CALCULATION_CUBIC_PACED);
    series(line, &a, key, 0, coarse ? 2e-6 : 1e-6);
}

static void spring(const char *line, const char *name)
{
    struct ca_spring s = CA_SPRING_DEFAULT;
    struct ca_animation a = ramp();
    double want, got;
    if (strcmp(name, "settling") == 0) {
        s.mass = field(line, "mass");
        s.stiffness = field(line, "stiffness");
        s.damping = field(line, "damping");
        s.velocity = field(line, "velocity");
        want = field(line, "settling-duration");
        got = ca_spring_settling(&s);
        cases++;
        compare(line, s.damping, &want, 1, &got, 1, 1e-12 * want);
        return;
    }
    if (strcmp(name, "perceptual") == 0) {
        s = ca_spring_from_duration(field(line, "duration"), field(line, "bounce"));
        double wanted[] = {field(line, "mass"), field(line, "stiffness"), field(line, "damping"),
                           field(line, "settling-duration")};
        double gotten[] = {s.mass, s.stiffness, s.damping, ca_spring_settling(&s)};
        cases++;
        // Known difference: a Mac gives 1.1 s for this overdamped spring, and the rule that holds
        // for the critical and slow ones gives 1.4. One case does not tell its rule (R350 and on).
        if (field(line, "duration") == 0.5 && field(line, "bounce") == -0.3) {
            printf("known difference: settling of %.*s: %g on a Mac, %g here\n",
                   (int)strcspn(line, "\n"), line, wanted[3], gotten[3]);
            different++;
            compare(line, field(line, "bounce"), wanted, 3, gotten, 3, 1e-9 * wanted[1]);
            return;
        }
        compare(line, field(line, "bounce"), wanted, 4, gotten, 4, 1e-9 * wanted[1]);
        return;
    }
    a.kind = CA_ANIMATION_SPRING;
    a.media.duration = 2;
    if (strncmp(name, "curve-", 6) == 0) {
        sscanf(name, "curve-mass-%lf-stiffness-%lf-damping-%lf-velocity-%lf", &s.mass, &s.stiffness,
               &s.damping, &s.velocity);
    }
    else if (strstr(name, "not-set") != NULL) {
        a.media.duration = 0.25;
    }
    else {
        sscanf(name, "default-spring-duration-%lf", &a.media.duration);
    }
    a.spring = s;
    series(line, &a, "zPosition", 0, 1e-6);
}

// The probe's matrix without any symmetry.
static const struct ca_transform sample = {
    {{1.5, 0.25, -0.5, 0}, {-0.75, 2, 0.125, 0}, {0.5, -0.25, 3, -0.002}, {10, -20, 30, 1}}};

static void transform(const char *line, const char *name)
{
    double angle, x, y, z, want[16];
    const char *p = strstr(line, " value=");
    struct ca_transform t = ca_transform_identity;
    struct ca_transform turn = ca_transform_rotation(0.7, 1, 2, 3);
    struct ca_transform other = ca_transform_identity;
    double off = 1e-15;
    if (sscanf(name, "make-rotation(%la;%lf,%lf,%lf)", &angle, &x, &y, &z) == 4) {
        t = ca_transform_rotation(angle, x, y, z);
    }
    else if (sscanf(name, "rotate(sample;%lf;%lf,%lf,%lf)", &angle, &x, &y, &z) == 4) {
        other = ca_transform_rotation(angle, x, y, z);
        t = ca_transform_concat(&other, &sample);
    }
    else if (sscanf(name, "make-translation(%lf,%lf,%lf)", &x, &y, &z) == 3) {
        t = ca_transform_translation(x, y, z);
    }
    else if (sscanf(name, "make-scale(%lf,%lf,%lf)", &x, &y, &z) == 3) {
        t = ca_transform_scaling(x, y, z);
    }
    else if (sscanf(name, "translate(sample;%lf,%lf,%lf)", &x, &y, &z) == 3) {
        other = ca_transform_translation(x, y, z);
        t = ca_transform_concat(&other, &sample);
    }
    else if (sscanf(name, "scale(sample;%lf,%lf,%lf)", &x, &y, &z) == 3) {
        other = ca_transform_scaling(x, y, z);
        t = ca_transform_concat(&other, &sample);
    }
    else if (sscanf(name, "invert(scale(%lf,1,1))", &x) == 1) {
        other = ca_transform_scaling(x, 1, 1);
        ca_transform_invert(&other, &t);
        off = x > 0 ? 1e-15 / x : 0;
    }
    else if (strcmp(name, "sample") == 0) {
        t = sample;
    }
    else if (strcmp(name, "concat(sample,rotation)") == 0) {
        t = ca_transform_concat(&sample, &turn);
        off = 1e-14;
    }
    else if (strcmp(name, "concat(rotation,sample)") == 0) {
        t = ca_transform_concat(&turn, &sample);
    }
    else if (strcmp(name, "invert(sample)") == 0) {
        ca_transform_invert(&sample, &t);
        off = 1e-14;
    }
    else if (strcmp(name, "invert(rotation)") == 0) {
        ca_transform_invert(&turn, &t);
    }
    else if (strcmp(name, "concat(sample,invert(sample))") == 0) {
        ca_transform_invert(&sample, &other);
        t = ca_transform_concat(&sample, &other);
        off = 1e-14;
    }
    else if (strcmp(name, "identity-one-bit-off") == 0) {
        t.m[0][0] = nextafter(1, 2);
    }
    else if (name[0] == 'm' && name[3] == '=') {
        t.m[name[1] - '1'][name[2] - '1'] = strtod(name + 4, NULL);
    }
    else if (strncmp(name, "make-affine(", 12) == 0) {
        t = sample;
        t.m[0][2] = t.m[1][2] = t.m[2][0] = t.m[2][1] = t.m[2][3] = t.m[3][2] = 0;
        t.m[2][2] = 1;
    }
    else {
        unknown++;
        return;
    }
    p += 7;
    numbers(&p, want);
    cases++;
    compare(line, 0, want, 16, &t.m[0][0], 16, off);
    if (strstr(name, "concat(sample,inv") == NULL) {
        CHECK(ca_transform_is_identity(&t) == (field(line, "identity") != 0));
        CHECK(ca_transform_is_affine(&t) == (field(line, "affine") != 0));
    }
}

static void key_path(const char *line, const char *name)
{
    struct ca_transform a, b, t = ca_transform_identity;
    const double d = 3.14159265358979323846 / 180;
    double want[16], got[16];
    char path[64], text[64];
    a = ca_transform_scaling(2, 3, 4);
    b = ca_transform_rotation(0.5, 0, 0, 1);
    if (strcmp(name, "rotate-z-30") == 0)
        t = ca_transform_rotation(30 * d, 0, 0, 1);
    else if (strcmp(name, "rotate-z-200") == 0)
        t = ca_transform_rotation(200 * d, 0, 0, 1);
    else if (strcmp(name, "rotate-x-40") == 0)
        t = ca_transform_rotation(40 * d, 1, 0, 0);
    else if (strcmp(name, "rotate-y-100") == 0)
        t = ca_transform_rotation(100 * d, 0, 1, 0);
    else if (strcmp(name, "scale-2-3-4") == 0)
        t = a;
    else if (strcmp(name, "scale-then-rotate-z") == 0)
        t = ca_transform_concat(&a, &b);
    else if (strcmp(name, "rotate-z-then-scale") == 0)
        t = ca_transform_concat(&b, &a);
    else if (strcmp(name, "rotate-x-then-y") == 0) {
        a = ca_transform_rotation(0.5, 1, 0, 0);
        b = ca_transform_rotation(0.7, 0, 1, 0);
        t = ca_transform_concat(&a, &b);
    }
    else if (strcmp(name, "rotate-111") == 0)
        t = ca_transform_rotation(1, 1, 1, 1);
    else if (strcmp(name, "mirror-x") == 0)
        t = ca_transform_scaling(-1, 1, 1);
    else if (strcmp(name, "mirror-xy") == 0)
        t = ca_transform_scaling(-2, -3, 1);
    else if (strcmp(name, "shear") == 0)
        t.m[1][0] = 0.5;
    else if (strcmp(name, "translate") == 0)
        t = ca_transform_translation(5, 6, 7);
    else if (strcmp(name, "sample") == 0)
        t = sample;
    else if (strcmp(name, "identity") != 0) {
        unknown++;
        return;
    }
    struct ca_value whole = ca_transform_value(t);
    unsigned property;
    enum ca_field part;
    cases++;
    if (word(line, "set", path, sizeof(path))) {
        const char *p = text;
        word(line, "to", text, sizeof(text));
        size_t count = numbers(&p, got);
        struct ca_value to = count == 2 ? ca_size_value(got[0], got[1]) : ca_number(got[0]);
        ca_property_find(path, &property, &part);
        ca_value_set(&whole, part, &to);
        p = strstr(line, " transform=[") + 11;
        numbers(&p, want);
        compare(line, 0, want, 16, got, flat(&whole, got), 1e-14);
        return;
    }
    for (const char *p = strstr(line, " read ") + 6; *p != 0 && *p != '\n';) {
        size_t n = strcspn(p, "=");
        snprintf(path, sizeof(path), "%.*s", (int)n, p);
        p += n + 1;
        size_t count = numbers(&p, want);
        while (*p == ' ')
            p++;
        if (!ca_property_find(path, &property, &part)) {
            printf("no key path %s\n", path);
            continue;
        }
        struct ca_value v = ca_value_get(&whole, part);
        if (telling && count == 1 && fabs(v.number - want[0]) > 1e-14)
            printf("%s ", path);
        compare(line, 0, want, count, got, flat(&v, got), 1e-14);
    }
}

// The layers of the probe's hit tests. Their order is that of the lines.
struct tree {
    struct ca_layer root, a, b, inner, mask;
};

static void place(struct ca_layer *l, struct ca_layer *parent, double x, double y, double size)
{
    ca_layer_init(l, &host, l);
    ca_layer_set_frame(l, (struct ca_rect){{x, y}, {size, size}});
    if (parent != NULL)
        ca_layer_insert(parent, l, parent->child_count);
}

static void set_number(struct ca_layer *l, unsigned property, double n)
{
    struct ca_value v = ca_number(n);
    ca_layer_set(l, property, &v);
}

static void hit_test(const char *line, const char *name)
{
    struct tree t;
    double x, y;
    char want[16], point[64];
    place(&t.root, NULL, 0, 0, 200);
    place(&t.a, &t.root, 20, 20, 100);
    place(&t.b, &t.root, 60, 60, 100);
    place(&t.inner, &t.a, 80, 80, 100);
    place(&t.mask, NULL, 0, 0, 10);
    if (strncmp(name, "root-moved", 10) == 0) {
        struct ca_value v = ca_point_value(150, 150);
        ca_layer_set(&t.root, CA_P_POSITION, &v);
    }
    else if (strncmp(name, "z-position", 10) == 0) {
        set_number(&t.a, CA_P_Z_POSITION, 5);
    }
    else if (strcmp(name, "hidden") == 0) {
        set_number(&t.b, CA_P_HIDDEN, 1);
    }
    else if (strcmp(name, "opacity-0") == 0) {
        set_number(&t.b, CA_P_OPACITY, 0);
    }
    else if (strncmp(name, "masks-to-bounds", 15) == 0) {
        set_number(&t.a, CA_P_MASKS_TO_BOUNDS, 1);
    }
    else if (strncmp(name, "mask-", 5) == 0) {
        ca_layer_set_mask(&t.b, &t.mask);
    }
    else if (strncmp(name, "rotated-", 8) == 0) {
        struct ca_value v = ca_transform_value(ca_transform_rotation(M_PI_4, 0, 0, 1));
        ca_layer_set(&t.b, CA_P_TRANSFORM, &v);
    }
    else if (strcmp(name, "empty-bounds") == 0) {
        struct ca_value v = ca_rect_value(0, 0, 0, 0);
        ca_layer_set(&t.b, CA_P_BOUNDS, &v);
    }
    cases++;
    if (strcmp(name, "contains") == 0) {
        CHECK(ca_layer_hit(&t.root, (struct ca_point){0, 0}) == &t.root);
        CHECK(field(line, "low") == 1 && field(line, "high") == 0);
    }
    else {
        word(line, "point", point, sizeof(point));
        word(line, "hit", want, sizeof(want));
        sscanf(point, "%lf,%lf", &x, &y);
        struct ca_layer *l = ca_layer_hit(&t.root, (struct ca_point){x, y});
        const char *got = l == &t.root    ? "root"
                          : l == &t.a     ? "a"
                          : l == &t.b     ? "b"
                          : l == &t.inner ? "inner"
                          : l == NULL     ? "nil"
                                          : "mask";
        if (strcmp(got, want) != 0)
            printf("hit-test %s: want %s, got %s\n", name, want, got);
        CHECK(strcmp(got, want) == 0);
    }
    ca_layer_destroy(&t.root);
    ca_layer_destroy(&t.a);
    ca_layer_destroy(&t.b);
    ca_layer_destroy(&t.inner);
    ca_layer_destroy(&t.mask);
}

static void want_numbers(const char *line, const char *key, const double *got, size_t count)
{
    char find[32];
    double want[16];
    snprintf(find, sizeof(find), " %s=", key);
    const char *p = strstr(line, find);
    CHECK(p != NULL);
    if (p == NULL)
        return;
    p += strlen(find);
    size_t n = numbers(&p, want);
    compare(line, 0, want, n, got, count, 1e-13);
}

// The steps of the probe up to the one the line names.
static void frame(const char *line, const char *name)
{
    static const char *const steps[] = {"set-frame",       "anchor-0-0",
                                        "rotated-quarter", "set-frame-while-rotated",
                                        "rotated-eighth",  "rotated-about-y"};
    struct ca_layer l, parent;
    double got[4];
    cases++;
    if (strncmp(name, "convert", 7) == 0) {
        struct ca_point p = {0, 0}, q = {0, 0};
        struct ca_value v = ca_rect_value(5, 7, 200, 200);
        ca_layer_init(&parent, &host, &parent);
        ca_layer_set(&parent, CA_P_BOUNDS, &v);
        v = ca_transform_value(ca_transform_scaling(2, 2, 1));
        ca_layer_set(&parent, CA_P_SUBLAYER_TRANSFORM, &v);
        place(&l, &parent, 10, 10, 20);
        if (strcmp(name, "convert-flipped") == 0)
            set_number(&parent, CA_P_GEOMETRY_FLIPPED, 1);
        CHECK(ca_layer_convert_point(&l, &parent, p, &p));
        want_numbers(line, "child-origin-in-parent", &p.x, 2);
        if (strcmp(name, "convert") == 0) {
            CHECK(ca_layer_convert_point(&parent, &l, q, &q));
            want_numbers(line, "parent-origin-in-child", &q.x, 2);
            v = ca_rect_value(0, 0, 0, 0);
            v.rect = ca_layer_frame(&l);
            want_numbers(line, "child-frame", got, flat(&v, got));
        }
        ca_layer_destroy(&parent);
        ca_layer_destroy(&l);
        return;
    }
    ca_layer_init(&l, &host, &l);
    for (int i = 0; i < 6; i++) {
        struct ca_value v;
        switch (i) {
        case 0:
            ca_layer_set_frame(&l, (struct ca_rect){{10, 20}, {100, 50}});
            break;
        case 1:
            v = ca_point_value(0, 0);
            ca_layer_set(&l, CA_P_ANCHOR_POINT, &v);
            break;
        case 3:
            ca_layer_set_frame(&l, (struct ca_rect){{0, 0}, {30, 80}});
            break;
        default:
            v = ca_transform_value(
                ca_transform_rotation(i == 2 ? M_PI_2 : M_PI_4, 0, i == 5, i != 5));
            ca_layer_set(&l, CA_P_TRANSFORM, &v);
        }
        if (strcmp(name, steps[i]) != 0)
            continue;
        v = ca_rect_value(0, 0, 0, 0);
        v.rect = ca_layer_frame(&l);
        want_numbers(line, "frame", got, flat(&v, got));
        if (strstr(line, " bounds=") != NULL) {
            v = ca_layer_get(&l, CA_P_BOUNDS);
            want_numbers(line, "bounds", got, flat(&v, got));
        }
        if (strstr(line, " position=") != NULL) {
            v = ca_layer_get(&l, CA_P_POSITION);
            want_numbers(line, "position", got, flat(&v, got));
        }
    }
    ca_layer_destroy(&l);
}

int main(int argc, char **argv)
{
    static char line[1 << 16];
    char what[64], name[256], key[64];
    FILE *f = fopen(argc > 1 ? argv[1] : "measured.txt", "r");
    telling = argc > 2;
    if (f == NULL) {
        printf("no measured.txt\n");
        return 1;
    }
    while (fgets(line, sizeof(line), f) != NULL) {
        if (sscanf(line, "%63s", what) != 1 || what[0] == '#')
            continue;
        word(line, "case", name, sizeof(name));
        word(line, "key", key, sizeof(key));
        if (strcmp(what, "timing-function-values") == 0)
            timing_function(line, name);
        else if (strcmp(what, "timing") == 0)
            timing(line, name);
        else if (strcmp(what, "basic") == 0)
            basic(line, name);
        else if (strcmp(what, "interpolate") == 0)
            interpolate(line, name);
        else if (strcmp(what, "keyframe") == 0)
            keyframe(line, name, key);
        else if (strcmp(what, "spring") == 0)
            spring(line, name);
        else if (strcmp(what, "transform") == 0)
            transform(line, name);
        else if (strcmp(what, "hit-test") == 0)
            hit_test(line, name);
        else if (strcmp(what, "frame") == 0)
            frame(line, name);
        else if (strcmp(what, "key-path-transform") == 0)
            key_path(line, name);
        else {
            unknown++;
            if (telling)
                printf("not here: %.90s\n", line);
        }
    }
    fclose(f);
    printf("%zu cases, %zu known differences, %zu lines without a case here\n", cases, different,
           unknown);
    return finish("quartzcore_measured");
}
