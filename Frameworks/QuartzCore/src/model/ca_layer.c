// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ca_transaction.h"

#include <math.h>
#include <string.h>

enum {
    ANIMATES = CA_TRAIT_ANIMATES,
    FADES = CA_TRAIT_FADES,
    LAYOUT = CA_TRAIT_LAYOUT,
    DISPLAY = CA_TRAIT_DISPLAY,
    GEOMETRY = CA_TRAIT_GEOMETRY,
};

static const struct ca_property_info table[] = {
#define PROPERTY(number, id, name, type, initial, traits) [number] = {name, type, traits},
#include "properties.def"
#undef PROPERTY
};

enum { TABLE_COUNT = sizeof(table) / sizeof(table[0]), SWITCHES = 32 };

struct ca_rare {
    uint32_t property;
    uint32_t type;
    double numbers[4];
    const void *object;
};

struct ca_property_info ca_property_info(unsigned property)
{
    return property < TABLE_COUNT ? table[property] : (struct ca_property_info){NULL, CA_NONE, 0};
}

struct ca_value ca_property_initial(unsigned property)
{
    switch (property) {
#define PROPERTY(number, id, name, type, initial, traits)                                          \
    case number:                                                                                   \
        return initial;
#include "properties.def"
#undef PROPERTY
    default:
        return CA_NO_VALUE;
    }
}

bool ca_property_find(const char *path, unsigned *property, enum ca_field *field)
{
    size_t length = strcspn(path, ".");
    for (unsigned i = 0; i < TABLE_COUNT; i++) {
        if (table[i].name == NULL || strncmp(table[i].name, path, length) != 0 ||
            table[i].name[length] != 0)
            continue;
        *property = i;
        *field = CA_FIELD_WHOLE;
        return path[length] == 0 || ca_field_find(table[i].type, path + length + 1, field);
    }
    return false;
}

// Memory and references.

static void *resize(const struct ca_host *host, void *block, size_t old_size, size_t size)
{
    return host->resize(host->context, block, old_size, size);
}

static void retain(const struct ca_host *host, const void *object)
{
    if (object != NULL)
        host->retain(host->context, object);
}

static void release(const struct ca_host *host, const void *object)
{
    if (object != NULL)
        host->release(host->context, object);
}

// Values.

void ca_layer_init(struct ca_layer *layer, const struct ca_host *host, const void *owner)
{
    *layer = (struct ca_layer){.host = host, .owner = owner, .anchor = {0.5, 0.5}, .opacity = 1};
    for (unsigned i = 0; i < SWITCHES; i++) {
        if (ca_property_info(i).name != NULL && ca_property_initial(i).number != 0)
            layer->switches |= 1u << i;
    }
}

static size_t rare_place(const struct ca_layer *layer, unsigned property)
{
    size_t i = 0;
    while (i < layer->rare_count && layer->rare[i].property < property)
        i++;
    return i;
}

static struct ca_value rare_value(const struct ca_rare *r)
{
    const double *n = r->numbers;
    switch ((enum ca_type)r->type) {
    case CA_NUMBER:
        return ca_number(n[0]);
    case CA_POINT:
        return ca_point_value(n[0], n[1]);
    case CA_SIZE:
        return ca_size_value(n[0], n[1]);
    case CA_RECT:
        return ca_rect_value(n[0], n[1], n[2], n[3]);
    case CA_COLOR: {
        struct ca_value v = ca_color_value(n[0], n[1], n[2], n[3]);
        v.color.source = r->object;
        return v;
    }
    case CA_OBJECT:
        return (struct ca_value){.type = CA_OBJECT, .object = r->object};
    default:
        return CA_NO_VALUE;
    }
}

static struct ca_rare rare_of(unsigned property, const struct ca_value *v)
{
    struct ca_rare r = {.property = property, .type = v->type};
    switch (v->type) {
    case CA_NUMBER:
        r.numbers[0] = v->number;
        break;
    case CA_POINT:
        r.numbers[0] = v->point.x;
        r.numbers[1] = v->point.y;
        break;
    case CA_SIZE:
        r.numbers[0] = v->size.width;
        r.numbers[1] = v->size.height;
        break;
    case CA_RECT:
        r.numbers[0] = v->rect.origin.x;
        r.numbers[1] = v->rect.origin.y;
        r.numbers[2] = v->rect.size.width;
        r.numbers[3] = v->rect.size.height;
        break;
    case CA_COLOR:
        r.numbers[0] = v->color.red;
        r.numbers[1] = v->color.green;
        r.numbers[2] = v->color.blue;
        r.numbers[3] = v->color.alpha;
        r.object = v->color.source;
        break;
    case CA_OBJECT:
        r.object = v->object;
        break;
    default:
        break;
    }
    return r;
}

struct ca_value ca_layer_get(const struct ca_layer *layer, unsigned property)
{
    if (property < SWITCHES && ca_property_info(property).name != NULL)
        return ca_number((layer->switches >> property) & 1);
    switch (property) {
    case CA_P_BOUNDS:
        return (struct ca_value){.type = CA_RECT, .rect = layer->bounds};
    case CA_P_POSITION:
        return (struct ca_value){.type = CA_POINT, .point = layer->position};
    case CA_P_ANCHOR_POINT:
        return (struct ca_value){.type = CA_POINT, .point = layer->anchor};
    case CA_P_Z_POSITION:
        return ca_number(layer->z);
    case CA_P_OPACITY:
        return ca_number((double)layer->opacity);
    case CA_P_TRANSFORM:
        return ca_transform_value(layer->transform ? *layer->transform : ca_transform_identity);
    case CA_P_SUBLAYER_TRANSFORM:
        return ca_transform_value(layer->sublayer_transform ? *layer->sublayer_transform
                                                            : ca_transform_identity);
    default:
        break;
    }
    size_t i = rare_place(layer, property);
    if (i < layer->rare_count && layer->rare[i].property == property)
        return rare_value(&layer->rare[i]);
    return ca_property_initial(property);
}

static bool has_nan(const struct ca_value *v)
{
    struct ca_rare r = rare_of(0, v);
    return isnan(r.numbers[0]) || isnan(r.numbers[1]) || isnan(r.numbers[2]) || isnan(r.numbers[3]);
}

static enum ca_status set_matrix(const struct ca_host *host, struct ca_transform **slot,
                                 const struct ca_transform *t)
{
    if (ca_transform_is_identity(t)) {
        if (*slot != NULL)
            resize(host, *slot, sizeof(**slot), 0);
        *slot = NULL;
        return CA_OK;
    }
    if (*slot == NULL) {
        *slot = resize(host, NULL, 0, sizeof(**slot));
        if (*slot == NULL)
            return CA_NO_MEMORY;
    }
    **slot = *t;
    return CA_OK;
}

static enum ca_status set_rare(struct ca_layer *layer, unsigned property,
                               const struct ca_value *value)
{
    size_t i = rare_place(layer, property);
    bool there = i < layer->rare_count && layer->rare[i].property == property;
    if (!there && layer->rare_count == layer->rare_room) {
        uint16_t room = (uint16_t)(layer->rare_room == 0 ? 2 : layer->rare_room * 2);
        struct ca_rare *more = resize(layer->host, layer->rare, layer->rare_room * sizeof(*more),
                                      room * sizeof(*more));
        if (more == NULL)
            return CA_NO_MEMORY;
        layer->rare = more;
        layer->rare_room = room;
    }
    const void *old = there ? layer->rare[i].object : NULL;
    if (!there) {
        memmove(&layer->rare[i + 1], &layer->rare[i],
                (layer->rare_count - i) * sizeof(layer->rare[0]));
        layer->rare_count++;
    }
    layer->rare[i] = rare_of(property, value);
    retain(layer->host, layer->rare[i].object);
    release(layer->host, old);
    return CA_OK;
}

enum ca_status ca_layer_set(struct ca_layer *layer, unsigned property, const struct ca_value *value)
{
    struct ca_property_info info = ca_property_info(property);
    bool nil = value->type == CA_NONE && (info.type == CA_COLOR || info.type == CA_OBJECT);
    if (info.name == NULL || (value->type != info.type && !nil))
        return CA_INVALID;
    if ((info.traits & GEOMETRY) && has_nan(value))
        return CA_INVALID;
    if (property < SWITCHES) {
        // Between no and yes an animation is yes from the middle on.
        uint32_t bit = 1u << property;
        uint32_t now = value->number != 0 ? layer->switches | bit : layer->switches & ~bit;
        if (now == layer->switches)
            return CA_SAME;
        layer->switches = now;
        return CA_OK;
    }
    struct ca_value old = ca_layer_get(layer, property);
    if (ca_value_equal(&old, value))
        return CA_SAME;
    switch (property) {
    case CA_P_BOUNDS:
        layer->bounds = value->rect;
        return CA_OK;
    case CA_P_POSITION:
        layer->position = value->point;
        return CA_OK;
    case CA_P_ANCHOR_POINT:
        layer->anchor = value->point;
        return CA_OK;
    case CA_P_Z_POSITION:
        layer->z = value->number;
        return CA_OK;
    case CA_P_OPACITY:
        layer->opacity = (float)value->number;
        return CA_OK;
    case CA_P_TRANSFORM:
        return set_matrix(layer->host, &layer->transform, &value->transform);
    case CA_P_SUBLAYER_TRANSFORM:
        return set_matrix(layer->host, &layer->sublayer_transform, &value->transform);
    default:
        return set_rare(layer, property, value);
    }
}

struct ca_media ca_layer_media(const struct ca_layer *layer)
{
    return layer->media != NULL ? *layer->media
                                : (struct ca_media){.speed = 1, .duration = INFINITY};
}

enum ca_status ca_layer_set_media(struct ca_layer *layer, const struct ca_media *media)
{
    if (layer->media == NULL) {
        layer->media = resize(layer->host, NULL, 0, sizeof(*media));
        if (layer->media == NULL)
            return CA_NO_MEMORY;
    }
    *layer->media = *media;
    return CA_OK;
}

// The tree.

void ca_layer_show(struct ca_layer *layer)
{
    const struct ca_layer *root = layer;
    while (root->parent != NULL)
        root = root->parent;
    if (!root->hosted)
        return;
    layer->shown = true;
    for (uint32_t i = 0; i < layer->child_count; i++) {
        if (!layer->children[i]->shown)
            ca_layer_show(layer->children[i]);
    }
    if (layer->mask != NULL && !layer->mask->shown)
        ca_layer_show(layer->mask);
}

static void hide(struct ca_layer *layer)
{
    if (!layer->shown)
        return;
    layer->shown = false;
    for (uint32_t i = 0; i < layer->child_count; i++)
        hide(layer->children[i]);
    if (layer->mask != NULL)
        hide(layer->mask);
}

void ca_layer_set_hosted(struct ca_layer *root, bool hosted)
{
    root->hosted = hosted;
    if (!hosted)
        hide(root);
}

bool ca_layer_is_inside(const struct ca_layer *layer, const struct ca_layer *ancestor)
{
    while (layer != NULL && layer != ancestor)
        layer = layer->parent;
    return layer != NULL;
}

static size_t child_place(const struct ca_layer *parent, const struct ca_layer *child)
{
    size_t i = 0;
    while (parent->children[i] != child)
        i++;
    return i;
}

static void take_out(struct ca_layer *parent, size_t i)
{
    parent->child_count--;
    memmove(&parent->children[i], &parent->children[i + 1],
            (parent->child_count - i) * sizeof(parent->children[0]));
}

static void put_in(struct ca_layer *parent, struct ca_layer *child, size_t i)
{
    memmove(&parent->children[i + 1], &parent->children[i],
            (parent->child_count - i) * sizeof(parent->children[0]));
    parent->children[i] = child;
    parent->child_count++;
}

// Out of its place, and still retained.
static void detach(struct ca_layer *layer)
{
    hide(layer);
    struct ca_layer *parent = layer->parent;
    if (layer->is_mask)
        parent->mask = NULL;
    else
        take_out(parent, child_place(parent, layer));
    layer->parent = NULL;
    layer->is_mask = false;
}

enum ca_status ca_layer_insert(struct ca_layer *parent, struct ca_layer *child, size_t index)
{
    if (ca_layer_is_inside(parent, child))
        return CA_INVALID;
    if (child->parent == parent && !child->is_mask) {
        size_t old = child_place(parent, child);
        if (index > parent->child_count - 1u)
            index = parent->child_count - 1u;
        if (index == old)
            return CA_SAME;
        take_out(parent, old);
        put_in(parent, child, index);
        return CA_OK;
    }
    if (parent->child_count == parent->child_room) {
        uint32_t room = parent->child_room == 0 ? 4 : parent->child_room * 2;
        struct ca_layer **more =
            room <= parent->child_room
                ? NULL
                : resize(parent->host, parent->children, parent->child_room * sizeof(*more),
                         room * sizeof(*more));
        if (more == NULL)
            return CA_NO_MEMORY;
        parent->children = more;
        parent->child_room = room;
    }
    retain(child->host, child->owner);
    if (child->parent != NULL)
        ca_layer_remove(child);
    put_in(parent, child, index < parent->child_count ? index : parent->child_count);
    child->parent = parent;
    return CA_OK;
}

void ca_layer_remove(struct ca_layer *layer)
{
    if (layer->parent == NULL)
        return;
    detach(layer);
    release(layer->host, layer->owner);
}

enum ca_status ca_layer_set_mask(struct ca_layer *layer, struct ca_layer *mask)
{
    struct ca_layer *old = layer->mask;
    if (mask == old)
        return CA_SAME;
    if (mask != NULL) {
        if (ca_layer_is_inside(layer, mask))
            return CA_INVALID;
        retain(mask->host, mask->owner);
        if (mask->parent != NULL)
            ca_layer_remove(mask);
    }
    if (old != NULL)
        detach(old);
    layer->mask = mask;
    if (mask != NULL) {
        mask->parent = layer;
        mask->is_mask = true;
    }
    if (old != NULL)
        release(old->host, old->owner);
    return CA_OK;
}

void ca_layer_destroy(struct ca_layer *layer)
{
    const struct ca_host *host = layer->host;
    ca_drop_animations(layer);
    ca_forget(layer);
    while (layer->child_count > 0)
        ca_layer_remove(layer->children[layer->child_count - 1]);
    if (layer->mask != NULL)
        ca_layer_remove(layer->mask);
    for (size_t i = 0; i < layer->rare_count; i++)
        release(host, layer->rare[i].object);
    resize(host, layer->children, layer->child_room * sizeof(layer->children[0]), 0);
    resize(host, layer->rare, layer->rare_room * sizeof(layer->rare[0]), 0);
    resize(host, layer->transform, sizeof(*layer->transform), 0);
    resize(host, layer->sublayer_transform, sizeof(*layer->sublayer_transform), 0);
    resize(host, layer->media, sizeof(*layer->media), 0);
    resize(host, layer->entries, layer->entry_room * sizeof(layer->entries[0]), 0);
    ca_layer_init(layer, host, layer->owner);
}

bool ca_layer_order(const struct ca_layer *layer, struct ca_layer **out)
{
    if (layer->child_count > 0)
        memcpy(out, layer->children, layer->child_count * sizeof(*out));
    return ca_layer_sort(layer->host, out, layer->child_count);
}

bool ca_layer_sort(const struct ca_host *host, struct ca_layer **out, size_t n)
{
    bool sorted = true;
    for (size_t i = 1; i < n; i++)
        sorted = sorted && out[i - 1]->z <= out[i]->z;
    if (sorted)
        return true;
    struct ca_layer **other = resize(host, NULL, 0, n * sizeof(*other));
    if (other == NULL)
        return false;
    // Merging keeps equal ones in their order.
    struct ca_layer **from = out;
    struct ca_layer **to = other;
    for (size_t width = 1; width < n; width *= 2) {
        for (size_t low = 0; low < n; low += 2 * width) {
            size_t middle = low + width < n ? low + width : n;
            size_t high = middle + width < n ? middle + width : n;
            size_t a = low;
            size_t b = middle;
            for (size_t i = low; i < high; i++) {
                bool left = a < middle && (b >= high || from[a]->z <= from[b]->z);
                to[i] = left ? from[a++] : from[b++];
            }
        }
        struct ca_layer **t = from;
        from = to;
        to = t;
    }
    if (from != out)
        memcpy(out, from, n * sizeof(*out));
    resize(host, other, n * sizeof(*other), 0);
    return true;
}

// Geometry.

static struct ca_point anchor_of(const struct ca_layer *l)
{
    return (struct ca_point){l->bounds.origin.x + l->anchor.x * l->bounds.size.width,
                             l->bounds.origin.y + l->anchor.y * l->bounds.size.height};
}

static struct ca_point flip(const struct ca_layer *l, struct ca_point p)
{
    if ((l->switches >> CA_P_GEOMETRY_FLIPPED) & 1)
        p.y = 2 * l->bounds.origin.y + l->bounds.size.height - p.y;
    return p;
}

// The layer's transform with its height over the superlayer's plane.
static struct ca_transform raised(const struct ca_layer *l)
{
    double anchor_z = ca_layer_get(l, CA_P_ANCHOR_POINT_Z).number;
    struct ca_transform down = ca_transform_translation(0, 0, -anchor_z);
    struct ca_transform up = ca_transform_translation(0, 0, l->z);
    struct ca_transform t = l->transform != NULL ? *l->transform : ca_transform_identity;
    t = ca_transform_concat(&down, &t);
    return ca_transform_concat(&t, &up);
}

// Whether heights and matrices play no part, so that moving is enough and exact.
static bool is_plain(const struct ca_layer *l)
{
    return l->transform == NULL && (l->parent == NULL || l->parent->sublayer_transform == NULL);
}

// The one matrix from around the layer's anchor to around `place`, where its superlayer's
// sublayerTransform acts.
static struct ca_transform step_of(const struct ca_layer *l, struct ca_point *place)
{
    struct ca_transform t = raised(l);
    *place = l->position;
    if (l->parent != NULL && l->parent->sublayer_transform != NULL) {
        *place = anchor_of(l->parent);
        struct ca_transform move =
            ca_transform_translation(l->position.x - place->x, l->position.y - place->y, 0);
        t = ca_transform_concat(&t, &move);
        t = ca_transform_concat(&t, l->parent->sublayer_transform);
    }
    return t;
}

bool ca_layer_point_up(const struct ca_layer *layer, struct ca_point p, struct ca_point *out)
{
    struct ca_point anchor = anchor_of(layer);
    p = flip(layer, p);
    if (is_plain(layer)) {
        *out = (struct ca_point){p.x + (layer->position.x - anchor.x),
                                 p.y + (layer->position.y - anchor.y)};
        return true;
    }
    struct ca_point place;
    struct ca_transform t = step_of(layer, &place);
    if (!ca_transform_point(&t, (struct ca_point){p.x - anchor.x, p.y - anchor.y}, out))
        return false;
    out->x += place.x;
    out->y += place.y;
    return true;
}

bool ca_layer_point_down(const struct ca_layer *layer, struct ca_point p, struct ca_point *out)
{
    struct ca_point anchor = anchor_of(layer);
    if (is_plain(layer)) {
        p = (struct ca_point){p.x - (layer->position.x - anchor.x),
                              p.y - (layer->position.y - anchor.y)};
        *out = flip(layer, p);
        return true;
    }
    struct ca_point place;
    struct ca_transform t = step_of(layer, &place);
    if (!ca_transform_point_back(&t, (struct ca_point){p.x - place.x, p.y - place.y}, out))
        return false;
    out->x += anchor.x;
    out->y += anchor.y;
    *out = flip(layer, *out);
    return true;
}

static size_t depth_of(const struct ca_layer *l)
{
    size_t n = 0;
    for (; l != NULL; l = l->parent)
        n++;
    return n;
}

// The nearest layer that both are in, or NULL.
static const struct ca_layer *common(const struct ca_layer *a, const struct ca_layer *b)
{
    size_t m = depth_of(a);
    size_t n = depth_of(b);
    for (; m > n; m--)
        a = a->parent;
    for (; n > m; n--)
        b = b->parent;
    while (a != b) {
        a = a->parent;
        b = b->parent;
    }
    return a;
}

// From `top`, which is `l` or around it, down to `l`. The layers in between are few; going from
// the top again for each needs no memory.
static bool point_down_to(const struct ca_layer *top, const struct ca_layer *l, struct ca_point *p)
{
    while (top != l) {
        const struct ca_layer *next = l;
        while (next->parent != top)
            next = next->parent;
        if (!ca_layer_point_down(next, *p, p))
            return false;
        top = next;
    }
    return true;
}

bool ca_layer_convert_point(const struct ca_layer *from, const struct ca_layer *to,
                            struct ca_point p, struct ca_point *out)
{
    const struct ca_layer *top = common(from, to);
    for (; from != top; from = from->parent) {
        if (!ca_layer_point_up(from, p, &p))
            return false;
    }
    if (!point_down_to(top, to, &p))
        return false;
    *out = p;
    return true;
}

struct box {
    double x0, y0, x1, y1;
};

static struct ca_point corner(struct ca_rect r, int i)
{
    return (struct ca_point){r.origin.x + (i & 1 ? r.size.width : 0),
                             r.origin.y + (i & 2 ? r.size.height : 0)};
}

static void grow(struct box *b, struct ca_point p, bool first)
{
    if (first)
        *b = (struct box){p.x, p.y, p.x, p.y};
    b->x0 = fmin(b->x0, p.x);
    b->y0 = fmin(b->y0, p.y);
    b->x1 = fmax(b->x1, p.x);
    b->y1 = fmax(b->y1, p.y);
}

static struct ca_rect box_rect(const struct box *b)
{
    return (struct ca_rect){{b->x0, b->y0}, {b->x1 - b->x0, b->y1 - b->y0}};
}

bool ca_layer_convert_rect(const struct ca_layer *from, const struct ca_layer *to,
                           struct ca_rect rect, struct ca_rect *out)
{
    struct box box = {0, 0, 0, 0};
    for (int i = 0; i < 4; i++) {
        struct ca_point p;
        if (!ca_layer_convert_point(from, to, corner(rect, i), &p))
            return false;
        grow(&box, p, i == 0);
    }
    *out = box_rect(&box);
    return true;
}

double ca_layer_convert_time(const struct ca_layer *from, const struct ca_layer *to, double time)
{
    const struct ca_layer *top = common(from, to);
    for (; from != top; from = from->parent) {
        if (from->media != NULL)
            time = ca_media_parent(from->media, time);
    }
    while (top != to) {
        const struct ca_layer *next = to;
        while (next->parent != top)
            next = next->parent;
        if (next->media != NULL)
            time = ca_media_local(next->media, time);
        top = next;
    }
    return time;
}

// The bounds carried over by the layer's own transform, without the superlayer's.
static struct ca_rect carried(const struct ca_layer *l, struct ca_size size)
{
    struct ca_point anchor = {l->anchor.x * size.width, l->anchor.y * size.height};
    struct ca_rect r = {{-anchor.x, -anchor.y}, size};
    struct box box = {0, 0, 0, 0};
    for (int i = 0; i < 4; i++) {
        struct ca_point p = corner(r, i);
        if (l->transform != NULL) {
            struct ca_transform t = raised(l);
            if (!ca_transform_point(&t, p, &p))
                continue;
        }
        grow(&box, p, i == 0);
    }
    return box_rect(&box);
}

struct ca_rect ca_layer_frame(const struct ca_layer *layer)
{
    struct ca_size size = layer->bounds.size;
    if (layer->transform == NULL && size.width >= 0 && size.height >= 0)
        return (struct ca_rect){{layer->position.x - layer->anchor.x * size.width,
                                 layer->position.y - layer->anchor.y * size.height},
                                size};
    struct ca_rect r = carried(layer, size);
    r.origin.x += layer->position.x;
    r.origin.y += layer->position.y;
    return r;
}

enum ca_status ca_layer_set_frame(struct ca_layer *layer, struct ca_rect frame)
{
    struct ca_value v = {.type = CA_RECT, .rect = frame};
    if (has_nan(&v))
        return CA_INVALID;
    if (frame.size.width < 0) {
        frame.origin.x += frame.size.width;
        frame.size.width = -frame.size.width;
    }
    if (frame.size.height < 0) {
        frame.origin.y += frame.size.height;
        frame.size.height = -frame.size.height;
    }
    struct ca_size size = frame.size;
    struct ca_point position = {frame.origin.x + layer->anchor.x * size.width,
                                frame.origin.y + layer->anchor.y * size.height};
    if (layer->transform != NULL) {
        const struct ca_transform *t = layer->transform;
        struct ca_transform back;
        struct ca_transform flat = {{{t->m[0][0], t->m[0][1], 0, 0},
                                     {t->m[1][0], t->m[1][1], 0, 0},
                                     {0, 0, 1, 0},
                                     {0, 0, 0, 1}}};
        if (ca_transform_invert(&flat, &back))
            size = (struct ca_size){
                fabs(frame.size.width * back.m[0][0]) + fabs(frame.size.height * back.m[1][0]),
                fabs(frame.size.width * back.m[0][1]) + fabs(frame.size.height * back.m[1][1])};
    }
    if (size.width == layer->bounds.size.width && size.height == layer->bounds.size.height &&
        position.x == layer->position.x && position.y == layer->position.y)
        return CA_SAME;
    layer->bounds.size = size;
    layer->position = position;
    return CA_OK;
}

bool ca_layer_contains(const struct ca_layer *layer, struct ca_point p)
{
    const struct ca_rect *b = &layer->bounds;
    return p.x >= b->origin.x && p.y >= b->origin.y && p.x < b->origin.x + b->size.width &&
           p.y < b->origin.y + b->size.height;
}

struct ca_layer *ca_layer_hit(struct ca_layer *layer, struct ca_point p)
{
    if (((layer->switches >> CA_P_HIDDEN) & 1) || layer->opacity == 0 ||
        !ca_layer_point_down(layer, p, &p))
        return NULL;
    bool inside = ca_layer_contains(layer, p);
    if (!inside && ((layer->switches >> CA_P_MASKS_TO_BOUNDS) & 1))
        return NULL;
    if (layer->mask != NULL && ca_layer_hit(layer->mask, p) == NULL)
        return NULL;
    size_t n = layer->child_count;
    if (n == 0)
        return inside ? layer : NULL;
    struct ca_layer **order = resize(layer->host, NULL, 0, n * sizeof(*order));
    struct ca_layer *found = NULL;
    if (order != NULL && ca_layer_order(layer, order)) {
        for (size_t i = n; found == NULL && i > 0; i--)
            found = ca_layer_hit(order[i - 1], p);
    }
    resize(layer->host, order, n * sizeof(*order), 0);
    return found != NULL ? found : inside ? layer : NULL;
}

// One axis: the bits are the margin before, the size and the margin after.
static void autoresize_axis(unsigned bits, double *origin, double *size, double from, double to)
{
    double part[3] = {*origin, *size, from - *origin - *size};
    double sum = 0;
    int count = 0;
    for (int i = 0; i < 3; i++) {
        if ((bits >> i) & 1) {
            sum += part[i];
            count++;
        }
    }
    if (count == 0 || to == from)
        return;
    // Each part that may change takes its share; parts that are all empty share evenly.
    for (int i = 0; i < 2; i++) {
        if ((bits >> i) & 1)
            part[i] += (to - from) * (sum != 0 ? part[i] / sum : 1.0 / count);
    }
    *origin = part[0];
    *size = part[1] > 0 ? part[1] : 0;
}

struct ca_rect ca_autoresize(unsigned mask, struct ca_rect frame, struct ca_size from,
                             struct ca_size to)
{
    autoresize_axis(mask & 7, &frame.origin.x, &frame.size.width, from.width, to.width);
    autoresize_axis((mask >> 3) & 7, &frame.origin.y, &frame.size.height, from.height, to.height);
    return frame;
}

// What is on screen.

size_t ca_layer_find_animation(const struct ca_layer *layer, const char *key)
{
    size_t i = 0;
    while (i < layer->entry_count &&
           (layer->entries[i].key == NULL || strcmp(layer->entries[i].key, key) != 0))
        i++;
    return i;
}

struct present {
    struct ca_layer *layer;
    enum ca_status status;
};

static struct ca_value present_get(void *context, unsigned property)
{
    const struct present *p = context;
    struct ca_value v = ca_layer_get(p->layer, property);
    if (v.type == CA_NONE) {
        // Nil is clear, or no object, and can be animated from.
        enum ca_type type = ca_property_info(property).type;
        v = type == CA_COLOR ? ca_color_value(0, 0, 0, 0) : (struct ca_value){.type = type};
    }
    return v;
}

static void present_set(void *context, unsigned property, const struct ca_value *value)
{
    struct present *p = context;
    if (ca_layer_set(p->layer, property, value) == CA_NO_MEMORY)
        p->status = CA_NO_MEMORY;
}

static void present_turn(void *context, double angle)
{
    struct ca_value turn = ca_transform_value(ca_transform_rotation(angle, 0, 0, 1));
    struct ca_value t = present_get(context, CA_P_TRANSFORM);
    t = ca_value_add(&t, &turn);
    present_set(context, CA_P_TRANSFORM, &t);
}

enum ca_status ca_layer_present(const struct ca_layer *layer, double time, struct ca_layer *out)
{
    out->bounds = layer->bounds;
    out->position = layer->position;
    out->anchor = layer->anchor;
    out->z = layer->z;
    out->opacity = layer->opacity;
    out->switches = layer->switches;
    const struct ca_host *host = out->host;
    if ((layer->transform != NULL &&
         set_matrix(host, &out->transform, layer->transform) != CA_OK) ||
        (layer->sublayer_transform != NULL &&
         set_matrix(host, &out->sublayer_transform, layer->sublayer_transform) != CA_OK) ||
        (layer->media != NULL && ca_layer_set_media(out, layer->media) != CA_OK))
        return CA_NO_MEMORY;
    for (size_t i = 0; i < layer->rare_count; i++) {
        struct ca_value v = rare_value(&layer->rare[i]);
        if (set_rare(out, layer->rare[i].property, &v) != CA_OK)
            return CA_NO_MEMORY;
    }
    struct present context = {out, CA_OK};
    struct ca_target target = {&context, present_get, present_set, present_turn};
    for (size_t i = 0; i < layer->entry_count; i++) {
        // One without a begin time yet stands at its start.
        const struct ca_entry *e = &layer->entries[i];
        if (e->started || e->animation->media.begin != 0)
            ca_animation_apply(e->animation, time, &target);
        else {
            struct ca_animation first = *e->animation;
            first.media.begin = time;
            ca_animation_apply(&first, time, &target);
        }
    }
    return context.status;
}
