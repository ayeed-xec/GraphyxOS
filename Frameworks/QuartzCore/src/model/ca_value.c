// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ca_value.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct ca_value ca_number(double v)
{
    return (struct ca_value){.type = CA_NUMBER, .number = v};
}

struct ca_value ca_point_value(double x, double y)
{
    return (struct ca_value){.type = CA_POINT, .point = {x, y}};
}

struct ca_value ca_size_value(double width, double height)
{
    return (struct ca_value){.type = CA_SIZE, .size = {width, height}};
}

struct ca_value ca_rect_value(double x, double y, double width, double height)
{
    return (struct ca_value){.type = CA_RECT, .rect = {{x, y}, {width, height}}};
}

struct ca_value ca_color_value(double red, double green, double blue, double alpha)
{
    return (struct ca_value){.type = CA_COLOR, .color = {red, green, blue, alpha, NULL}};
}

struct ca_value ca_transform_value(struct ca_transform t)
{
    return (struct ca_value){.type = CA_TRANSFORM, .transform = t};
}

// The numbers of a value that is nothing but numbers. 0 for the others.
static int numbers_of(const struct ca_value *v, double out[4])
{
    switch (v->type) {
    case CA_NUMBER:
        out[0] = v->number;
        return 1;
    case CA_POINT:
        out[0] = v->point.x;
        out[1] = v->point.y;
        return 2;
    case CA_SIZE:
        out[0] = v->size.width;
        out[1] = v->size.height;
        return 2;
    case CA_RECT:
        out[0] = v->rect.origin.x;
        out[1] = v->rect.origin.y;
        out[2] = v->rect.size.width;
        out[3] = v->rect.size.height;
        return 4;
    case CA_VECTOR:
        out[0] = v->vector.x;
        out[1] = v->vector.y;
        out[2] = v->vector.z;
        return 3;
    case CA_COLOR:
        out[0] = v->color.red;
        out[1] = v->color.green;
        out[2] = v->color.blue;
        out[3] = v->color.alpha;
        return 4;
    case CA_NONE:
    case CA_TRANSFORM:
    case CA_OBJECT:
        break;
    }
    return 0;
}

static struct ca_value from_numbers(enum ca_type type, const double n[4])
{
    struct ca_value v = {.type = type};
    switch (type) {
    case CA_NUMBER:
        v.number = n[0];
        break;
    case CA_POINT:
        v.point = (struct ca_point){n[0], n[1]};
        break;
    case CA_SIZE:
        v.size = (struct ca_size){n[0], n[1]};
        break;
    case CA_RECT:
        v.rect = (struct ca_rect){{n[0], n[1]}, {n[2], n[3]}};
        break;
    case CA_VECTOR:
        v.vector = (struct ca_vector3){n[0], n[1], n[2]};
        break;
    case CA_COLOR:
        v.color = (struct ca_color){n[0], n[1], n[2], n[3], NULL};
        break;
    case CA_NONE:
    case CA_TRANSFORM:
    case CA_OBJECT:
        v.type = CA_NONE;
        break;
    }
    return v;
}

bool ca_value_equal(const struct ca_value *a, const struct ca_value *b)
{
    if (a->type != b->type)
        return false;
    if (a->type == CA_NONE)
        return true;
    if (a->type == CA_OBJECT)
        return a->object == b->object;
    if (a->type == CA_TRANSFORM)
        return ca_transform_equal(&a->transform, &b->transform);
    if (a->type == CA_COLOR)
        return a->color.red == b->color.red && a->color.green == b->color.green &&
               a->color.blue == b->color.blue && a->color.alpha == b->color.alpha &&
               a->color.source == b->color.source;
    double x[4];
    double y[4];
    int n = numbers_of(a, x);
    numbers_of(b, y);
    for (int i = 0; i < n; i++) {
        if (!(x[i] == y[i]))
            return false;
    }
    return true;
}

struct ca_value ca_value_mix(const struct ca_value *a, const struct ca_value *b, double t)
{
    if (t == 0)
        return *a;
    if (t == 1)
        return *b;
    if (a->type == b->type) {
        if (a->type == CA_TRANSFORM)
            return ca_transform_value(ca_transform_mix(&a->transform, &b->transform, t));
        double x[4];
        double y[4];
        int n = numbers_of(a, x);
        if (n > 0) {
            numbers_of(b, y);
            for (int i = 0; i < n; i++)
                x[i] += (y[i] - x[i]) * t;
            return from_numbers(a->type, x);
        }
    }
    return t < 0.5 ? *a : *b;
}

static struct ca_value combine(const struct ca_value *a, const struct ca_value *b, double sign)
{
    double x[4];
    double y[4];
    int n = numbers_of(a, x);
    numbers_of(b, y);
    for (int i = 0; i < n; i++)
        x[i] += sign * y[i];
    return from_numbers(a->type, x);
}

struct ca_value ca_value_add(const struct ca_value *base, const struct ca_value *delta)
{
    double unused[4];
    if (base->type != delta->type)
        return *delta;
    if (base->type == CA_TRANSFORM)
        return ca_transform_value(ca_transform_concat(&delta->transform, &base->transform));
    return numbers_of(base, unused) > 0 ? combine(base, delta, 1) : *delta;
}

struct ca_value ca_value_subtract(const struct ca_value *sum, const struct ca_value *delta)
{
    double unused[4];
    if (sum->type != delta->type)
        return *sum;
    if (sum->type == CA_TRANSFORM) {
        struct ca_transform back;
        if (!ca_transform_invert(&delta->transform, &back))
            return *sum;
        return ca_transform_value(ca_transform_concat(&back, &sum->transform));
    }
    return numbers_of(sum, unused) > 0 ? combine(sum, delta, -1) : *sum;
}

struct ca_value ca_value_times(const struct ca_value *v, double times)
{
    if (v->type == CA_TRANSFORM) {
        struct ca_transform r = ca_transform_identity;
        struct ca_transform power = v->transform;
        uint64_t left = times < 1 ? 0 : times < 1e18 ? (uint64_t)times : (uint64_t)1e18;
        for (; left != 0; left >>= 1) {
            if (left & 1)
                r = ca_transform_concat(&r, &power);
            power = ca_transform_concat(&power, &power);
        }
        return ca_transform_value(r);
    }
    double x[4];
    int n = numbers_of(v, x);
    for (int i = 0; i < n; i++)
        x[i] *= times;
    return n > 0 ? from_numbers(v->type, x) : *v;
}

double ca_value_distance(const struct ca_value *a, const struct ca_value *b)
{
    if (a->type != b->type)
        return 1;
    double sum = 0;
    if (a->type == CA_TRANSFORM) {
        for (int i = 0; i < 16; i++) {
            double d = a->transform.m[i / 4][i % 4] - b->transform.m[i / 4][i % 4];
            sum += d * d;
        }
        return sqrt(sum);
    }
    double x[4];
    double y[4];
    int n = numbers_of(a, x);
    if (n == 0)
        return 1;
    numbers_of(b, y);
    for (int i = 0; i < n; i++)
        sum += (x[i] - y[i]) * (x[i] - y[i]);
    return sqrt(sum);
}

static const struct {
    enum ca_type whole;
    enum ca_field field;
    enum ca_type part;
    const char *name;
} fields[] = {
    {CA_POINT, CA_FIELD_X, CA_NUMBER, "x"},
    {CA_POINT, CA_FIELD_Y, CA_NUMBER, "y"},
    {CA_SIZE, CA_FIELD_WIDTH, CA_NUMBER, "width"},
    {CA_SIZE, CA_FIELD_HEIGHT, CA_NUMBER, "height"},
    {CA_RECT, CA_FIELD_ORIGIN, CA_POINT, "origin"},
    {CA_RECT, CA_FIELD_ORIGIN_X, CA_NUMBER, "origin.x"},
    {CA_RECT, CA_FIELD_ORIGIN_Y, CA_NUMBER, "origin.y"},
    {CA_RECT, CA_FIELD_SIZE, CA_SIZE, "size"},
    {CA_RECT, CA_FIELD_SIZE_WIDTH, CA_NUMBER, "size.width"},
    {CA_RECT, CA_FIELD_SIZE_HEIGHT, CA_NUMBER, "size.height"},
    {CA_TRANSFORM, CA_FIELD_ROTATION, CA_NUMBER, "rotation"},
    {CA_TRANSFORM, CA_FIELD_ROTATION_X, CA_NUMBER, "rotation.x"},
    {CA_TRANSFORM, CA_FIELD_ROTATION_Y, CA_NUMBER, "rotation.y"},
    {CA_TRANSFORM, CA_FIELD_ROTATION_Z, CA_NUMBER, "rotation.z"},
    {CA_TRANSFORM, CA_FIELD_SCALE, CA_NUMBER, "scale"},
    {CA_TRANSFORM, CA_FIELD_SCALE_X, CA_NUMBER, "scale.x"},
    {CA_TRANSFORM, CA_FIELD_SCALE_Y, CA_NUMBER, "scale.y"},
    {CA_TRANSFORM, CA_FIELD_SCALE_Z, CA_NUMBER, "scale.z"},
    {CA_TRANSFORM, CA_FIELD_TRANSLATION, CA_SIZE, "translation"},
    {CA_TRANSFORM, CA_FIELD_TRANSLATION_X, CA_NUMBER, "translation.x"},
    {CA_TRANSFORM, CA_FIELD_TRANSLATION_Y, CA_NUMBER, "translation.y"},
    {CA_TRANSFORM, CA_FIELD_TRANSLATION_Z, CA_NUMBER, "translation.z"},
};

#define FIELD_COUNT (sizeof(fields) / sizeof(fields[0]))

bool ca_field_find(enum ca_type type, const char *name, enum ca_field *field)
{
    for (size_t i = 0; i < FIELD_COUNT; i++) {
        if (fields[i].whole == type && strcmp(fields[i].name, name) == 0) {
            *field = fields[i].field;
            return true;
        }
    }
    return false;
}

enum ca_type ca_field_type(enum ca_type whole, enum ca_field field)
{
    if (field == CA_FIELD_WHOLE)
        return whole;
    for (size_t i = 0; i < FIELD_COUNT; i++) {
        if (fields[i].whole == whole && fields[i].field == field)
            return fields[i].part;
    }
    return CA_NONE;
}

// The parts of any matrix. One that is flat has lost its rotation: its rows say how long they
// are, and no turn is assumed.
static struct ca_transform_parts parts_of(const struct ca_transform *t)
{
    struct ca_transform_parts p;
    if (ca_transform_decompose(t, &p)) {
        // A key path's scales are measured upright to the rows before, not along the rows.
        p.scale.y *= p.across_y;
        p.shear_xy /= p.across_y;
        p.scale.z *= p.across_z;
        p.shear_xz /= p.across_z;
        p.shear_yz /= p.across_z;
        p.across_y = p.across_z = 1;
        // Of a mirrored matrix a key path turns all three scales around, and not the first alone.
        if (p.scale.x < 0) {
            struct ca_quaternion q = p.rotation;
            p.scale.y = -p.scale.y;
            p.scale.z = -p.scale.z;
            p.shear_xy = -p.shear_xy;
            p.shear_xz = -p.shear_xz;
            p.rotation = (struct ca_quaternion){-q.w, q.z, -q.y, q.x};
        }
        return p;
    }
    return (struct ca_transform_parts){
        .scale = {t->m[0][0], t->m[1][1], t->m[2][2]},
        .across_y = 1,
        .across_z = 1,
        .rotation = {0, 0, 0, 1},
        .translation = {t->m[3][0], t->m[3][1], t->m[3][2]},
        .perspective = {0, 0, 0, 1},
    };
}

static struct ca_vector3 turns_of(const struct ca_transform_parts *p)
{
    struct ca_vector3 a = ca_quaternion_angles(p->rotation);
    if (p->scale.x < 0 && a.x >= M_PI)
        a.x = -M_PI;
    return a;
}

static struct ca_value transform_field(const struct ca_transform *t, enum ca_field field)
{
    struct ca_transform_parts p = parts_of(t);
    switch (field) {
    case CA_FIELD_ROTATION_X:
        return ca_number(turns_of(&p).x);
    case CA_FIELD_ROTATION_Y:
        return ca_number(turns_of(&p).y);
    case CA_FIELD_ROTATION:
    case CA_FIELD_ROTATION_Z:
        return ca_number(turns_of(&p).z);
    case CA_FIELD_SCALE:
        return ca_number((p.scale.x + p.scale.y + p.scale.z) / 3);
    case CA_FIELD_SCALE_X:
        return ca_number(p.scale.x);
    case CA_FIELD_SCALE_Y:
        return ca_number(p.scale.y);
    case CA_FIELD_SCALE_Z:
        return ca_number(p.scale.z);
    case CA_FIELD_TRANSLATION:
        return ca_size_value(p.translation.x, p.translation.y);
    case CA_FIELD_TRANSLATION_X:
        return ca_number(p.translation.x);
    case CA_FIELD_TRANSLATION_Y:
        return ca_number(p.translation.y);
    case CA_FIELD_TRANSLATION_Z:
        return ca_number(p.translation.z);
    default:
        return CA_NO_VALUE;
    }
}

static void set_transform_field(struct ca_transform *t, enum ca_field field,
                                const struct ca_value *v)
{
    struct ca_transform_parts p = parts_of(t);
    struct ca_vector3 turn = turns_of(&p);
    bool turned = false;
    bool moved = false;
    switch (field) {
    case CA_FIELD_ROTATION_X:
        turn.x = v->number;
        turned = true;
        break;
    case CA_FIELD_ROTATION_Y:
        turn.y = v->number;
        turned = true;
        break;
    case CA_FIELD_ROTATION:
    case CA_FIELD_ROTATION_Z:
        turn.z = v->number;
        turned = true;
        break;
    case CA_FIELD_SCALE:
        p.scale = (struct ca_vector3){v->number, v->number, v->number};
        break;
    case CA_FIELD_SCALE_X:
        p.scale.x = v->number;
        break;
    case CA_FIELD_SCALE_Y:
        p.scale.y = v->number;
        break;
    case CA_FIELD_SCALE_Z:
        p.scale.z = v->number;
        break;
    case CA_FIELD_TRANSLATION:
        p.translation.x = v->size.width;
        p.translation.y = v->size.height;
        moved = true;
        break;
    case CA_FIELD_TRANSLATION_X:
        p.translation.x = v->number;
        moved = true;
        break;
    case CA_FIELD_TRANSLATION_Y:
        p.translation.y = v->number;
        moved = true;
        break;
    case CA_FIELD_TRANSLATION_Z:
        p.translation.z = v->number;
        moved = true;
        break;
    default:
        return;
    }
    // A move of a matrix without perspective touches three entries; the others keep their bits.
    if (moved && t->m[0][3] == 0 && t->m[1][3] == 0 && t->m[2][3] == 0 && t->m[3][3] == 1) {
        t->m[3][0] = p.translation.x;
        t->m[3][1] = p.translation.y;
        t->m[3][2] = p.translation.z;
        return;
    }
    if (turned)
        p.rotation = ca_quaternion_from_angles(turn);
    *t = ca_transform_recompose(&p);
}

struct ca_value ca_value_get(const struct ca_value *whole, enum ca_field field)
{
    if (field == CA_FIELD_WHOLE)
        return *whole;
    if (ca_field_type(whole->type, field) == CA_NONE)
        return CA_NO_VALUE;
    const struct ca_rect *r = &whole->rect;
    switch (field) {
    case CA_FIELD_X:
        return ca_number(whole->point.x);
    case CA_FIELD_Y:
        return ca_number(whole->point.y);
    case CA_FIELD_WIDTH:
        return ca_number(whole->size.width);
    case CA_FIELD_HEIGHT:
        return ca_number(whole->size.height);
    case CA_FIELD_ORIGIN:
        return ca_point_value(r->origin.x, r->origin.y);
    case CA_FIELD_ORIGIN_X:
        return ca_number(r->origin.x);
    case CA_FIELD_ORIGIN_Y:
        return ca_number(r->origin.y);
    case CA_FIELD_SIZE:
        return ca_size_value(r->size.width, r->size.height);
    case CA_FIELD_SIZE_WIDTH:
        return ca_number(r->size.width);
    case CA_FIELD_SIZE_HEIGHT:
        return ca_number(r->size.height);
    default:
        return transform_field(&whole->transform, field);
    }
}

bool ca_value_set(struct ca_value *whole, enum ca_field field, const struct ca_value *part)
{
    enum ca_type type = ca_field_type(whole->type, field);
    if (type == CA_NONE || part->type != type)
        return false;
    struct ca_rect *r = &whole->rect;
    switch (field) {
    case CA_FIELD_WHOLE:
        *whole = *part;
        break;
    case CA_FIELD_X:
        whole->point.x = part->number;
        break;
    case CA_FIELD_Y:
        whole->point.y = part->number;
        break;
    case CA_FIELD_WIDTH:
        whole->size.width = part->number;
        break;
    case CA_FIELD_HEIGHT:
        whole->size.height = part->number;
        break;
    case CA_FIELD_ORIGIN:
        r->origin = part->point;
        break;
    case CA_FIELD_ORIGIN_X:
        r->origin.x = part->number;
        break;
    case CA_FIELD_ORIGIN_Y:
        r->origin.y = part->number;
        break;
    case CA_FIELD_SIZE:
        r->size = part->size;
        break;
    case CA_FIELD_SIZE_WIDTH:
        r->size.width = part->number;
        break;
    case CA_FIELD_SIZE_HEIGHT:
        r->size.height = part->number;
        break;
    default:
        set_transform_field(&whole->transform, field, part);
        break;
    }
    return true;
}
