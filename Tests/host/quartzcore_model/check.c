// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The layer tree, its geometry and its transactions, with a host that counts memory and
// references and writes down every call, so that a leak or a call too many is a failure.

#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "ca_transaction.h"
#include "check.h"

// An object of the program: a layer's owner, an animation, a color or a block.
struct object {
    int count;
    char name;
    bool is_layer;
    bool leaving; // its last owner has let it go
    struct ca_layer layer;
    struct ca_animation animation;
    void (*on_layout)(struct object *self);
};

static size_t memory;
static long fail_after = -1; // allocations that still work; -1: all
static int objects;
static char calls[4096];
static size_t call_count;
static struct ca_thread main_thread;
static double sent_at;
static struct ca_changes sent_changes[8];

static void note(char what, char who)
{
    if (call_count + 3 < sizeof(calls)) {
        calls[call_count++] = what;
        calls[call_count++] = who;
        calls[call_count] = 0;
    }
}

static bool noted(const char *want)
{
    bool ok = strcmp(calls, want) == 0;
    if (!ok)
        printf("    calls \"%s\", want \"%s\"\n", calls, want);
    call_count = 0;
    calls[0] = 0;
    return ok;
}

static void *host_resize(void *context, void *block, size_t old_size, size_t size)
{
    (void)context;
    if (block == NULL)
        old_size = 0;
    if (size == 0) {
        memory -= old_size;
        free(block);
        return NULL;
    }
    if (fail_after == 0)
        return NULL;
    if (fail_after > 0)
        fail_after--;
    // Always a new place, so that a pointer to the old one is found out.
    void *more = malloc(size);
    if (more == NULL)
        abort();
    if (block != NULL)
        memcpy(more, block, old_size < size ? old_size : size);
    free(block);
    memory += size - old_size;
    return more;
}

static void keep(void *context, const void *object)
{
    (void)context;
    ((struct object *)(uintptr_t)object)->count++;
}

static void drop(void *context, const void *object)
{
    (void)context;
    struct object *o = (struct object *)(uintptr_t)object;
    if (--o->count > 0)
        return;
    if (o->is_layer)
        ca_layer_destroy(&o->layer);
    free(o);
    objects--;
}

// What is kept goes at the end of each part.
static struct object *pool[1 << 16];
static size_t pool_count;

static bool host_keep(void *context, const void *owner)
{
    if (((const struct object *)owner)->leaving)
        return false;
    if (pool_count == sizeof(pool) / sizeof(pool[0]))
        abort();
    keep(context, owner);
    pool[pool_count++] = (struct object *)(uintptr_t)owner;
    return true;
}

static void empty_pool(void)
{
    while (pool_count > 0)
        drop(NULL, pool[--pool_count]);
}

static void host_arm(void *context, struct ca_thread *thread)
{
    (void)context;
    CHECK(thread->implicit);
    note('A', '-');
}

static void host_layout(void *context, const void *owner)
{
    (void)context;
    struct object *o = (struct object *)(uintptr_t)owner;
    note('L', o->name);
    if (o->on_layout != NULL)
        o->on_layout(o);
}

static void host_display(void *context, const void *owner)
{
    (void)context;
    note('D', ((const struct object *)owner)->name);
}

static void host_send(void *context, struct ca_layer *const *layers, size_t count, double now)
{
    (void)context;
    sent_at = now;
    for (size_t i = 0; i < count; i++) {
        note('S', ((const struct object *)layers[i]->owner)->name);
        if (i < 8)
            sent_changes[i] = layers[i]->changes;
    }
}

static void host_started(void *context, const void *object)
{
    (void)context;
    note('B', ((const struct object *)object)->name);
}

static void host_stopped(void *context, const void *object, bool finished)
{
    (void)context;
    note(finished ? 'E' : 'X', ((const struct object *)object)->name);
}

static void host_complete(void *context, const void *block)
{
    (void)context;
    note('C', ((const struct object *)block)->name);
}

static const struct ca_host host = {
    .resize = host_resize,
    .retain = keep,
    .release = drop,
    .keep = host_keep,
    .arm = host_arm,
    .layout = host_layout,
    .display = host_display,
    .send = host_send,
    .started = host_started,
    .stopped = host_stopped,
    .complete = host_complete,
};

static struct object *make(char name)
{
    struct object *o = calloc(1, sizeof(*o));
    if (o == NULL)
        abort();
    o->count = 1;
    o->name = name;
    objects++;
    return o;
}

static struct object *make_layer(char name)
{
    struct object *o = make(name);
    o->is_layer = true;
    ca_layer_init(&o->layer, &host, o);
    return o;
}

static struct object *make_box(char name, double x, double y, double w, double h)
{
    struct object *o = make_layer(name);
    CHECK(ca_layer_set_frame(&o->layer, (struct ca_rect){{x, y}, {w, h}}) != CA_INVALID);
    return o;
}

static void let_go(struct object *o)
{
    drop(NULL, o);
}

// Nothing is left, and the next part starts anew.
static void clean(void)
{
    empty_pool();
    ca_thread_destroy(&main_thread);
    CHECK(memory == 0);
    CHECK(objects == 0);
    call_count = 0;
    calls[0] = 0;
}

static void same_rect(struct ca_rect got, double x, double y, double w, double h, double off)
{
    NEAR(got.origin.x, x, off);
    NEAR(got.origin.y, y, off);
    NEAR(got.size.width, w, off);
    NEAR(got.size.height, h, off);
}

static void properties(void)
{
    struct object *o = make_layer('a');
    struct ca_layer *l = &o->layer;
    unsigned count = 0;
    for (unsigned i = 0; i < CA_PROPERTY_LIMIT; i++) {
        struct ca_property_info info = ca_property_info(i);
        if (info.name == NULL)
            continue;
        count++;
        unsigned found;
        enum ca_field field;
        CHECK(ca_property_find(info.name, &found, &field) && found == i && field == CA_FIELD_WHOLE);
        struct ca_value v = ca_layer_get(l, i);
        struct ca_value initial = ca_property_initial(i);
        CHECK(ca_value_equal(&v, &initial));
        CHECK(v.type == info.type || (v.type == CA_NONE && info.type >= CA_COLOR));
        CHECK(ca_layer_set(l, i, &v) == CA_SAME);
        struct ca_value wrong = {.type = CA_VECTOR};
        CHECK(ca_layer_set(l, i, &wrong) == CA_INVALID);
    }
    CHECK(count == 44);
    CHECK(memory == 0); // a plain layer is its structure and nothing more
    CHECK(sizeof(struct ca_layer) <= 256);

    unsigned p;
    enum ca_field f;
    CHECK(ca_property_find("bounds.size.width", &p, &f) && p == CA_P_BOUNDS &&
          f == CA_FIELD_SIZE_WIDTH);
    CHECK(ca_property_find("transform.rotation.z", &p, &f) && p == CA_P_TRANSFORM &&
          f == CA_FIELD_ROTATION_Z);
    CHECK(!ca_property_find("bound", &p, &f));
    CHECK(!ca_property_find("boundsX", &p, &f));
    CHECK(!ca_property_find("bounds.middle", &p, &f));
    CHECK(!ca_property_find("frame", &p, &f));
    CHECK(!ca_property_find("", &p, &f));

    // Rare values in any order come back, and keep what they refer to.
    struct ca_value v = ca_number(4);
    CHECK(ca_layer_set(l, CA_P_CORNER_RADIUS, &v) == CA_OK);
    v = ca_number(9);
    CHECK(ca_layer_set(l, CA_P_SHADOW_RADIUS, &v) == CA_OK);
    struct object *image = make('i');
    v = (struct ca_value){.type = CA_OBJECT, .object = image};
    CHECK(ca_layer_set(l, CA_P_CONTENTS, &v) == CA_OK);
    CHECK(image->count == 2);
    struct object *paint = make('p');
    v = ca_color_value(1, 0.5, 0, 1);
    v.color.source = paint;
    CHECK(ca_layer_set(l, CA_P_BACKGROUND_COLOR, &v) == CA_OK);
    CHECK(ca_layer_set(l, CA_P_BACKGROUND_COLOR, &v) == CA_SAME);
    CHECK(paint->count == 2);
    NEAR(ca_layer_get(l, CA_P_CORNER_RADIUS).number, 4, 0);
    NEAR(ca_layer_get(l, CA_P_SHADOW_RADIUS).number, 9, 0);
    CHECK(ca_layer_get(l, CA_P_CONTENTS).object == image);
    NEAR(ca_layer_get(l, CA_P_BACKGROUND_COLOR).color.green, 0.5, 0);
    v = CA_NO_VALUE;
    CHECK(ca_layer_set(l, CA_P_CONTENTS, &v) == CA_OK);
    CHECK(image->count == 1);
    // Nil is a value of its own where the default is a color.
    CHECK(ca_layer_set(l, CA_P_BORDER_COLOR, &v) == CA_OK);
    CHECK(ca_layer_get(l, CA_P_BORDER_COLOR).type == CA_NONE);
    CHECK(ca_layer_set(l, CA_P_OPACITY, &v) == CA_INVALID);
    v = ca_point_value(NAN, 0);
    CHECK(ca_layer_set(l, CA_P_POSITION, &v) == CA_INVALID);
    v = ca_rect_value(0, 0, 1, NAN);
    CHECK(ca_layer_set(l, CA_P_BOUNDS, &v) == CA_INVALID);
    CHECK(ca_layer_set_frame(l, v.rect) == CA_INVALID);
    let_go(image);
    let_go(o);
    CHECK(paint->count == 1);
    let_go(paint);
    clean();
}

static void tree(void)
{
    struct object *o[5];
    for (int i = 0; i < 5; i++)
        o[i] = make_layer((char)('a' + i));
    struct ca_layer *a = &o[0]->layer;
    struct ca_layer *b = &o[1]->layer;
    struct ca_layer *c = &o[2]->layer;
    struct ca_layer *d = &o[3]->layer;
    struct ca_layer *e = &o[4]->layer;
    CHECK(ca_layer_insert(a, b, 99) == CA_OK);
    CHECK(ca_layer_insert(a, c, 0) == CA_OK);
    CHECK(ca_layer_insert(a, d, 1) == CA_OK);
    CHECK(a->children[0] == c && a->children[1] == d && a->children[2] == b);
    CHECK(o[1]->count == 2);
    CHECK(ca_layer_insert(a, c, 99) == CA_OK);
    CHECK(a->children[0] == d && a->children[1] == b && a->children[2] == c);
    CHECK(ca_layer_insert(a, c, 2) == CA_SAME);
    CHECK(o[2]->count == 2);

    // No layer inside itself, by sublayers or masks.
    CHECK(ca_layer_insert(a, a, 0) == CA_INVALID);
    CHECK(ca_layer_insert(b, e, 0) == CA_OK);
    CHECK(ca_layer_insert(e, a, 0) == CA_INVALID);
    CHECK(ca_layer_set_mask(e, a) == CA_INVALID);
    CHECK(ca_layer_set_mask(e, e) == CA_INVALID);

    // From one place to another keeps one reference; so does becoming a mask and a sublayer again.
    CHECK(ca_layer_insert(c, e, 0) == CA_OK);
    CHECK(b->child_count == 0 && e->parent == c && o[4]->count == 2);
    CHECK(ca_layer_set_mask(b, e) == CA_OK);
    CHECK(c->child_count == 0 && b->mask == e && e->parent == b && o[4]->count == 2);
    CHECK(ca_layer_set_mask(b, e) == CA_SAME);
    CHECK(ca_layer_insert(b, e, 0) == CA_OK);
    CHECK(b->mask == NULL && b->child_count == 1 && o[4]->count == 2);
    CHECK(ca_layer_set_mask(b, d) == CA_OK);
    CHECK(ca_layer_set_mask(b, NULL) == CA_OK);
    CHECK(d->parent == NULL && o[3]->count == 1);
    ca_layer_remove(d);

    // By height, equal ones in their order.
    static const double z[] = {3, 0, -1, 3, 0, 7, -1, 0};
    static const int want[] = {2, 6, 1, 4, 7, 0, 3, 5};
    struct object *many[8];
    for (int i = 0; i < 8; i++) {
        many[i] = make_layer((char)('0' + i));
        struct ca_value v = ca_number(z[i]);
        ca_layer_set(&many[i]->layer, CA_P_Z_POSITION, &v);
        CHECK(ca_layer_insert(d, &many[i]->layer, 99) == CA_OK);
        let_go(many[i]);
    }
    struct ca_layer *order[8];
    CHECK(ca_layer_order(d, order));
    for (int i = 0; i < 8; i++)
        CHECK(order[i] == &many[want[i]]->layer);
    for (int i = 0; i < 5; i++)
        let_go(o[i]);
    clean();
}

static void geometry(void)
{
    struct object *root = make_box('r', 0, 0, 400, 300);
    struct object *a = make_box('a', 10, 20, 100, 50);
    struct object *b = make_box('b', 5, 6, 40, 20);
    ca_layer_insert(&root->layer, &a->layer, 0);
    ca_layer_insert(&a->layer, &b->layer, 0);
    NEAR(a->layer.position.x, 60, 0);
    NEAR(a->layer.position.y, 45, 0);
    same_rect(ca_layer_frame(&a->layer), 10, 20, 100, 50, 0);
    struct ca_point p;
    CHECK(ca_layer_convert_point(&b->layer, &root->layer, (struct ca_point){1, 2}, &p));
    NEAR(p.x, 16, 0);
    NEAR(p.y, 28, 0);
    CHECK(ca_layer_convert_point(&root->layer, &b->layer, p, &p));
    NEAR(p.x, 1, 0);
    NEAR(p.y, 2, 0);

    // Scrolled: the bounds' origin is what stands at the corner.
    struct ca_value v = ca_rect_value(0, 30, 100, 50);
    ca_layer_set(&a->layer, CA_P_BOUNDS, &v);
    CHECK(ca_layer_convert_point(&b->layer, &root->layer, (struct ca_point){1, 2}, &p));
    NEAR(p.y, -2, 0);
    v = ca_rect_value(0, 0, 100, 50);
    ca_layer_set(&a->layer, CA_P_BOUNDS, &v);

    // Flipped: what was at the bottom is at the top.
    v = ca_number(1);
    ca_layer_set(&a->layer, CA_P_GEOMETRY_FLIPPED, &v);
    CHECK(ca_layer_convert_point(&b->layer, &root->layer, (struct ca_point){1, 2}, &p));
    NEAR(p.x, 16, 0);
    NEAR(p.y, 20 + 50 - 8, 0);
    CHECK(ca_layer_convert_point(&root->layer, &b->layer, p, &p));
    NEAR(p.y, 2, 0);
    v = ca_number(0);
    ca_layer_set(&a->layer, CA_P_GEOMETRY_FLIPPED, &v);

    // A quarter turn about the middle: 100 by 50 covers 50 by 100.
    v = ca_transform_value(ca_transform_rotation(M_PI / 2, 0, 0, 1));
    ca_layer_set(&a->layer, CA_P_TRANSFORM, &v);
    same_rect(ca_layer_frame(&a->layer), 35, -5, 50, 100, 1e-12);
    CHECK(ca_layer_set_frame(&a->layer, (struct ca_rect){{0, 0}, {20, 60}}) == CA_OK);
    same_rect(a->layer.bounds, 0, 0, 60, 20, 1e-12);
    same_rect(ca_layer_frame(&a->layer), 0, 0, 20, 60, 1e-12);
    struct ca_rect r;
    CHECK(ca_layer_convert_rect(&a->layer, &root->layer, a->layer.bounds, &r));
    same_rect(r, 0, 0, 20, 60, 1e-12);

    // The superlayer's sublayerTransform acts about its own anchor point.
    v = ca_transform_value(ca_transform_identity);
    ca_layer_set(&a->layer, CA_P_TRANSFORM, &v);
    ca_layer_set_frame(&a->layer, (struct ca_rect){{200, 150}, {10, 10}});
    v = ca_transform_value(ca_transform_scaling(2, 2, 1));
    ca_layer_set(&root->layer, CA_P_SUBLAYER_TRANSFORM, &v);
    CHECK(ca_layer_convert_rect(&a->layer, &root->layer, a->layer.bounds, &r));
    same_rect(r, 200, 150, 20, 20, 1e-12);

    // With an eye at 100, a layer 50 high is twice as large.
    struct ca_transform eye = ca_transform_identity;
    eye.m[2][3] = -1.0 / 100;
    v = ca_transform_value(eye);
    ca_layer_set(&root->layer, CA_P_SUBLAYER_TRANSFORM, &v);
    v = ca_number(50);
    ca_layer_set(&a->layer, CA_P_Z_POSITION, &v);
    CHECK(ca_layer_convert_rect(&a->layer, &root->layer, a->layer.bounds, &r));
    same_rect(r, 200, 150, 20, 20, 1e-12);
    v = ca_number(100);
    ca_layer_set(&a->layer, CA_P_Z_POSITION, &v);
    CHECK(!ca_layer_convert_rect(&a->layer, &root->layer, a->layer.bounds, &r));

    for (int i = 0; i < 2000; i++) {
        struct object *l = make_box('x', random_in(-50, 50), random_in(-50, 50), 30, 40);
        struct ca_transform turn = ca_transform_rotation(random_in(-3, 3), 0, 0, 1);
        struct ca_transform size = ca_transform_scaling(random_in(0.2, 3), random_in(-3, -0.2), 1);
        v = ca_transform_value(ca_transform_concat(&size, &turn));
        ca_layer_set(&l->layer, CA_P_TRANSFORM, &v);
        struct ca_point q = {random_in(-99, 99), random_in(-99, 99)};
        CHECK(ca_layer_point_up(&l->layer, q, &p) && ca_layer_point_down(&l->layer, p, &p));
        NEAR(p.x, q.x, 1e-9);
        NEAR(p.y, q.y, 1e-9);
        // However it is turned, the middle of the frame is the one that was set; only scaled, all.
        struct ca_rect want = {{random_in(-9, 9), random_in(-9, 9)}, {12, 34}};
        ca_layer_set_frame(&l->layer, want);
        r = ca_layer_frame(&l->layer);
        NEAR(r.origin.x + r.size.width / 2, want.origin.x + 6, 1e-11);
        NEAR(r.origin.y + r.size.height / 2, want.origin.y + 17, 1e-11);
        v = ca_transform_value(size);
        ca_layer_set(&l->layer, CA_P_TRANSFORM, &v);
        ca_layer_set_frame(&l->layer, want);
        same_rect(ca_layer_frame(&l->layer), want.origin.x, want.origin.y, 12, 34, 1e-11);
        let_go(l);
    }

    // Time: twice as fast from 10 on, then held at 3.
    struct ca_media m = {.begin = 10, .speed = 2};
    ca_layer_set_media(&a->layer, &m);
    NEAR(ca_layer_convert_time(NULL, &b->layer, 15), 10, 0);
    NEAR(ca_layer_convert_time(&b->layer, NULL, 10), 15, 0);
    NEAR(ca_layer_convert_time(&root->layer, &a->layer, 11), 2, 0);
    m = (struct ca_media){.speed = 0, .offset = 3};
    ca_layer_set_media(&b->layer, &m);
    NEAR(ca_layer_convert_time(NULL, &b->layer, 99), 3, 0);

    let_go(b);
    let_go(a);
    let_go(root);
    clean();
}

static void hits(void)
{
    struct object *root = make_box('r', 0, 0, 100, 100);
    struct object *a = make_box('a', 10, 10, 50, 50);
    struct object *b = make_box('b', 30, 30, 50, 50);
    struct object *c = make_box('c', 40, 40, 100, 5);
    ca_layer_insert(&root->layer, &a->layer, 9);
    ca_layer_insert(&root->layer, &b->layer, 9);
    ca_layer_insert(&b->layer, &c->layer, 9);
#define HIT(x, y) ca_layer_hit(&root->layer, (struct ca_point){(x), (y)})
    CHECK(HIT(5, 5) == &root->layer);
    CHECK(HIT(15, 15) == &a->layer);
    CHECK(HIT(40, 40) == &b->layer);
    CHECK(HIT(75, 72) == &c->layer);
    CHECK(HIT(85, 72) == &c->layer); // the part of c outside b, which does not mask
    CHECK(HIT(100, 50) == NULL);     // the far edge is outside
    struct ca_value v = ca_number(1);
    ca_layer_set(&a->layer, CA_P_Z_POSITION, &v);
    CHECK(HIT(40, 40) == &a->layer);
    ca_layer_set(&a->layer, CA_P_HIDDEN, &v);
    CHECK(HIT(40, 40) == &b->layer);
#undef HIT
    let_go(c);
    let_go(b);
    let_go(a);
    let_go(root);
    clean();

    struct ca_rect f = {{10, 10}, {30, 40}};
    struct ca_size from = {100, 100};
    struct ca_size to = {200, 50};
    same_rect(ca_autoresize(0, f, from, to), 10, 10, 30, 40, 0);
    same_rect(ca_autoresize(2, f, from, to), 10, 10, 130, 40, 0);
    same_rect(ca_autoresize(1, f, from, to), 110, 10, 30, 40, 0);
    same_rect(ca_autoresize(4, f, from, to), 10, 10, 30, 40, 0);
    same_rect(ca_autoresize(7 | 7 << 3, f, from, to), 20, 5, 60, 20, 1e-12);
    same_rect(ca_autoresize(16, f, from, to), 10, 10, 30, 0, 0);
}

static enum ca_status change(struct object *o, double opacity)
{
    struct ca_value v = ca_number(opacity);
    return ca_change(&main_thread, &o->layer, CA_P_OPACITY, &v);
}

static void relayout(struct object *self)
{
    // Changes made while laying out go with the same commit, and may set the transaction up.
    CHECK(ca_set_disabled(&main_thread, true) == CA_OK);
    struct ca_value v = ca_number(0.5);
    for (uint32_t i = 0; i < self->layer.child_count; i++)
        CHECK(ca_change(&main_thread, self->layer.children[i], CA_P_OPACITY, &v) <= CA_SAME);
}

static void endless(struct object *self)
{
    CHECK(ca_set_needs_layout(&main_thread, &self->layer) == CA_OK);
}

static void transactions(void)
{
    struct object *a = make_layer('a');
    struct object *b = make_layer('b');
    // The implicit one: armed once, each layer sent once, with what was changed.
    CHECK(change(a, 0.5) == CA_OK);
    CHECK(change(a, 0.25) == CA_OK);
    CHECK(change(a, 0.25) == CA_SAME);
    CHECK(change(b, 0.5) == CA_OK);
    CHECK(noted("A-"));
    ca_flush(&main_thread, 7);
    CHECK(noted("SaSb"));
    NEAR(sent_at, 7, 0);
    CHECK(sent_changes[0].bits[CA_P_OPACITY / 64] == (uint64_t)1 << CA_P_OPACITY % 64);
    ca_flush(&main_thread, 8);
    CHECK(noted(""));

    // An explicit one alone commits by itself, the outermost of nested ones.
    CHECK(ca_commit(&main_thread, 0) == CA_INVALID);
    CHECK(ca_begin(&main_thread) == CA_OK);
    CHECK(ca_begin(&main_thread) == CA_OK);
    change(a, 1);
    CHECK(ca_commit(&main_thread, 1) == CA_OK);
    CHECK(noted(""));
    CHECK(ca_commit(&main_thread, 2) == CA_OK);
    CHECK(noted("Sa"));
    CHECK(main_thread.depth == 0);
    // After a change that waits, it goes with that one.
    change(a, 0.5);
    ca_begin(&main_thread);
    change(b, 1);
    ca_commit(&main_thread, 3);
    CHECK(noted("A-"));
    ca_flush(&main_thread, 4);
    CHECK(noted("SaSb"));
    // A flush inside waits for the outermost commit.
    change(a, 1);
    ca_begin(&main_thread);
    change(b, 0.5);
    ca_flush(&main_thread, 5);
    CHECK(noted("A-"));
    ca_commit(&main_thread, 6);
    CHECK(noted("SaSb"));

    // Settings: the nearest transaction that has one.
    struct ca_curve curve;
    NEAR(ca_duration(&main_thread), 0.25, 0);
    ca_begin(&main_thread);
    ca_set_duration(&main_thread, 2);
    ca_begin(&main_thread);
    NEAR(ca_duration(&main_thread), 2, 0);
    ca_set_disabled(&main_thread, true);
    ca_set_curve(&main_thread, &CA_CURVE_EASE_IN);
    CHECK(ca_disabled(&main_thread) && ca_curve_set(&main_thread, &curve));
    struct object *keys = make('v');
    CHECK(ca_set_values(&main_thread, keys) == CA_OK);
    CHECK(ca_values(&main_thread, 0) == keys && ca_values(&main_thread, 1) == NULL);
    CHECK(ca_set_values(&main_thread, keys) == CA_OK && keys->count == 2);
    let_go(keys);
    ca_commit(&main_thread, 0);
    CHECK(ca_values(&main_thread, 0) == NULL && ca_values(&main_thread, 9) == NULL);
    CHECK(!ca_disabled(&main_thread) && !ca_curve_set(&main_thread, &curve));
    ca_commit(&main_thread, 0);
    CHECK(noted(""));

    // Layout from the top, then display, each once; what they change goes along.
    ca_layer_insert(&a->layer, &b->layer, 0);
    a->on_layout = relayout;
    ca_set_needs_display(&main_thread, &b->layer);
    ca_set_needs_layout(&main_thread, &b->layer);
    ca_set_needs_layout(&main_thread, &a->layer);
    ca_set_needs_layout(&main_thread, &a->layer);
    CHECK(noted("A-"));
    ca_flush(&main_thread, 0);
    CHECK(noted("LaLbDbSbSa"));
    CHECK(main_thread.depth == 0);
    ca_set_needs_layout(&main_thread, &b->layer);
    ca_set_needs_layout(&main_thread, &a->layer);
    ca_layout_if_needed(&b->layer);
    CHECK(noted("A-LaLb"));
    ca_flush(&main_thread, 0);
    CHECK(noted("SbSa"));
    // One that never settles does not hang, and goes on in the next turn.
    a->on_layout = endless;
    ca_set_needs_layout(&main_thread, &a->layer);
    ca_flush(&main_thread, 0);
    CHECK(call_count == 2 * (1 + 100 + 1 + 1));
    CHECK(strcmp(calls + call_count - 4, "SaA-") == 0);
    a->on_layout = NULL;
    call_count = 0;
    ca_flush(&main_thread, 0);
    CHECK(noted("LaSa"));

    // Bounds ask for layout, and for display where that is wanted.
    struct ca_value v = ca_rect_value(0, 0, 5, 5);
    ca_change(&main_thread, &b->layer, CA_P_BOUNDS, &v);
    ca_flush(&main_thread, 0);
    CHECK(noted("A-LbSb"));
    v = ca_number(1);
    ca_change(&main_thread, &b->layer, CA_P_NEEDS_DISPLAY_ON_BOUNDS_CHANGE, &v);
    v = ca_rect_value(0, 0, 6, 5);
    ca_change(&main_thread, &b->layer, CA_P_BOUNDS, &v);
    ca_flush(&main_thread, 0);
    CHECK(noted("A-LbDbSb"));

    // Changed on two threads: the later commit takes both changes, once.
    struct ca_thread other = {.host = &host};
    change(b, 0.125);
    v = ca_number(0);
    CHECK(ca_change(&other, &b->layer, CA_P_DOUBLE_SIDED, &v) == CA_OK);
    CHECK(noted("A-A-"));
    ca_flush(&main_thread, 0);
    CHECK(noted(""));
    ca_flush(&other, 0);
    CHECK(noted("Sb"));
    CHECK(sent_changes[0].bits[0] == ((uint64_t)1 << CA_P_OPACITY | 1u << CA_P_DOUBLE_SIDED));
    ca_thread_destroy(&other);

    // A layer that goes away before the commit is not sent.
    struct object *c = make_layer('c');
    change(a, 0);
    change(c, 0);
    change(b, 0);
    let_go(c);
    CHECK(noted("A-"));
    ca_flush(&main_thread, 0);
    CHECK(noted("SaSb"));
    let_go(b);
    let_go(a);
    clean();
}

static struct object *add(struct object *layer, const char *key, char name, double duration,
                          bool stays)
{
    struct object *o = make(name);
    o->animation = (struct ca_animation){.property = CA_P_OPACITY, .media = CA_MEDIA_DEFAULT};
    o->animation.media.duration = duration;
    o->animation.from = ca_number(0);
    o->animation.to = ca_number(1);
    CHECK(ca_add_animation(&main_thread, &layer->layer, key, &o->animation, o, stays) == CA_OK);
    drop(NULL, o); // the layer has it now
    return o;
}

static void set_block(char name)
{
    struct object *o = make(name);
    CHECK(ca_set_completion(&main_thread, o) == CA_OK);
    CHECK(ca_completion_block(&main_thread) == o);
    drop(NULL, o);
}

static double shown(struct object *o, double time)
{
    struct ca_layer out;
    ca_layer_init(&out, &host, NULL);
    CHECK(ca_layer_present(&o->layer, ca_layer_convert_time(NULL, &o->layer, time), &out) == CA_OK);
    double v = ca_layer_get(&out, CA_P_OPACITY).number;
    ca_layer_destroy(&out);
    return v;
}

// What is on screen of a layer without animations is the layer, property for property.
static void copies(void)
{
    struct object *o = make_layer('a');
    struct object *image = make('i');
    for (unsigned i = 0; i < CA_PROPERTY_LIMIT; i++) {
        struct ca_value v = ca_property_initial(i);
        switch (ca_property_info(i).name != NULL ? ca_property_info(i).type : CA_NONE) {
        case CA_NUMBER:
            v.number = i < 32 ? 1 - v.number : 1 + i;
            break;
        case CA_POINT:
            v.point.x = i;
            break;
        case CA_SIZE:
            v.size.width = i;
            break;
        case CA_RECT:
            v.rect.size.height = i;
            break;
        case CA_TRANSFORM:
            v.transform.m[3][1] = i;
            break;
        case CA_COLOR:
            v = ca_color_value(0.25, 0.5, 0.75, 1);
            v.color.source = image;
            break;
        case CA_OBJECT:
            v = (struct ca_value){.type = CA_OBJECT, .object = image};
            break;
        default:
            continue;
        }
        CHECK(ca_layer_set(&o->layer, i, &v) == CA_OK);
    }
    struct ca_layer out;
    ca_layer_init(&out, &host, NULL);
    CHECK(ca_layer_present(&o->layer, 0, &out) == CA_OK);
    for (unsigned i = 0; i < CA_PROPERTY_LIMIT; i++) {
        struct ca_value a = ca_layer_get(&o->layer, i);
        struct ca_value b = ca_layer_get(&out, i);
        struct ca_value initial = ca_property_initial(i);
        CHECK(ca_value_equal(&a, &b));
        CHECK(ca_property_info(i).name == NULL || !ca_value_equal(&b, &initial));
    }
    ca_layer_destroy(&out);
    let_go(o);
    CHECK(image->count == 1);
    let_go(image);
    clean();
}

static void animations(void)
{
    struct object *a = make_layer('a');
    // Begins with the commit, ends after its duration, which is the transaction's.
    ca_begin(&main_thread);
    ca_set_duration(&main_thread, 4);
    set_block('1');
    struct object *x = add(a, "k", 'x', 0, false);
    NEAR(x->animation.media.duration, 4, 0);
    NEAR(shown(a, 50), 0, 0);
    ca_commit(&main_thread, 100);
    CHECK(noted("BxSa"));
    NEAR(shown(a, 101), 0.25, 0);
    NEAR(ca_layer_get(&a->layer, CA_P_OPACITY).number, 1, 0);
    NEAR(ca_end_animations(&a->layer, 101), 104, 0);
    CHECK(noted(""));
    CHECK(ca_end_animations(&a->layer, 104) == INFINITY);
    CHECK(noted("ExC1"));
    CHECK(a->layer.entry_count == 0);

    // The same key takes the place of the first; without a key there is no such thing.
    add(a, "k", 'x', 1, false);
    add(a, NULL, 'y', 1, false);
    add(a, NULL, 'z', 1, false);
    add(a, "k", 'w', 1, false);
    CHECK(noted("A-Xx"));
    CHECK(a->layer.entry_count == 3);
    CHECK(ca_remove_animation(&main_thread, &a->layer, "none") == CA_SAME);
    CHECK(ca_remove_animation(&main_thread, &a->layer, "k") == CA_OK);
    CHECK(noted("Xw"));
    ca_flush(&main_thread, 0);
    CHECK(noted("ByBzSa"));
    CHECK(ca_remove_all_animations(&main_thread, &a->layer) == CA_OK);
    ca_flush(&main_thread, 0);
    CHECK(noted("A-XyXzSa"));

    // Blocks: at once without animations; an inner transaction counts for the outer one; a block
    // that is replaced waits only for what it has.
    ca_begin(&main_thread);
    set_block('1');
    ca_begin(&main_thread);
    set_block('2');
    add(a, "k", 'x', 1, false);
    ca_commit(&main_thread, 0);
    CHECK(noted(""));
    set_block('3');
    ca_commit(&main_thread, 10);
    CHECK(noted("BxSaC3"));
    ca_end_animations(&a->layer, 11);
    CHECK(noted("ExC2C1"));
    ca_begin(&main_thread);
    set_block('1');
    ca_commit(&main_thread, 0);
    CHECK(noted("C1"));

    // One that stays is over once, and still shows its end when it fills forwards.
    struct ca_value v = ca_number(0.5);
    ca_change(&main_thread, &a->layer, CA_P_OPACITY, &v);
    x = add(a, "k", 'x', 1, true);
    x->animation.media.fill = CA_FILL_FORWARDS;
    ca_flush(&main_thread, 20);
    ca_end_animations(&a->layer, 30);
    ca_end_animations(&a->layer, 31);
    CHECK(noted("A-BxSaEx"));
    NEAR(shown(a, 40), 1, 1.1e-6); // the end is 1e-6 s before the end
    ca_remove_animation(&main_thread, &a->layer, "k");
    CHECK(noted("A-"));
    NEAR(shown(a, 40), 0.5, 0);

    // Its own begin time is kept; on a layer that stands still nothing ends.
    x = add(a, "k", 'x', 2, false);
    x->animation.media.begin = 60;
    NEAR(shown(a, 50), 0.5, 0);
    ca_flush(&main_thread, 50);
    NEAR(x->animation.media.begin, 60, 0);
    NEAR(shown(a, 61), 0.5, 0);
    struct ca_media still = {.speed = 0, .offset = 60.5};
    ca_layer_set_media(&a->layer, &still);
    NEAR(shown(a, 1000), 0.25, 0);
    CHECK(ca_end_animations(&a->layer, 1000) == INFINITY);
    CHECK(a->layer.entry_count == 1);

    // A layer that goes away ends its animations and the blocks that wait for them.
    call_count = 0;
    ca_begin(&main_thread);
    set_block('1');
    add(a, NULL, 'y', 1, false);
    ca_commit(&main_thread, 0);
    CHECK(noted("BySa"));
    let_go(a);
    CHECK(noted("XxXyC1"));
    clean();
}

// Each allocation in turn fails: nothing breaks, nothing is lost, and what was refused is undone.
static void no_memory(void)
{
    for (long n = 0; n < 40; n++) {
        struct object *a = make_layer('a');
        struct object *b = make_layer('b');
        struct object *x = make('x');
        x->animation = (struct ca_animation){.property = CA_P_OPACITY, .media = CA_MEDIA_DEFAULT};
        struct object *block = make('1');
        fail_after = n;
        bool begun = ca_begin(&main_thread) == CA_OK;
        enum ca_status status = ca_layer_insert(&a->layer, &b->layer, 0);
        CHECK((status == CA_OK) == (b->layer.parent == &a->layer));
        CHECK(b->count == (status == CA_OK ? 2 : 1));
        struct ca_value v = ca_transform_value(ca_transform_scaling(2, 2, 2));
        status = ca_change(&main_thread, &b->layer, CA_P_TRANSFORM, &v);
        CHECK((status == CA_OK) == (b->layer.transform != NULL));
        v = ca_number(5);
        status = ca_change(&main_thread, &b->layer, CA_P_CORNER_RADIUS, &v);
        NEAR(ca_layer_get(&b->layer, CA_P_CORNER_RADIUS).number, status == CA_OK ? 5 : 0, 0);
        status = ca_set_completion(&main_thread, block);
        CHECK(block->count == (status == CA_OK ? 2 : 1));
        status = ca_add_animation(&main_thread, &b->layer, "key", &x->animation, x, false);
        CHECK(x->count == (status == CA_OK ? 2 : 1));
        CHECK(b->layer.entry_count == (status == CA_OK ? 1 : 0));
        if (begun)
            CHECK(ca_commit(&main_thread, 1) == CA_OK);
        ca_flush(&main_thread, 1);
        ca_end_animations(&b->layer, 9);
        fail_after = -1;
        ca_flush(&main_thread, 1);
        CHECK(block->count == 1);
        let_go(block);
        let_go(x);
        let_go(a);
        let_go(b);
        clean();
    }
}

// Changes, commits and ends of layers in any order: each layer that is there and was changed is
// sent once.
static void random_commits(void)
{
    enum { N = 30 };
    struct object *o[N] = {NULL};
    bool changed[N] = {false};
    for (int step = 0; step < 20000; step++) {
        size_t i = random_bits() % N;
        uint64_t kind = random_bits() % 16;
        if (kind == 0) {
            call_count = 0;
            calls[0] = 0;
            ca_flush(&main_thread, 0);
            size_t want = 0;
            bool right = true;
            for (size_t k = 0; k < N; k++) {
                char name[] = {'S', (char)('A' + k), 0};
                right = right && (strstr(calls, name) != NULL) == changed[k];
                want += changed[k];
                changed[k] = false;
            }
            CHECK(right && call_count == 2 * want);
        }
        else if (o[i] == NULL) {
            o[i] = make_layer((char)('A' + i));
        }
        else if (kind < 4) {
            let_go(o[i]);
            o[i] = NULL;
            changed[i] = false;
        }
        else if (change(o[i], random_in(0, 1)) == CA_OK) {
            changed[i] = true;
        }
    }
    for (size_t i = 0; i < N; i++) {
        if (o[i] != NULL)
            let_go(o[i]);
    }
    clean();
}

// Random moves of layers, against a plain list of parents.
static void random_trees(void)
{
    enum { N = 24 };
    struct object *o[N];
    int parent[N];
    for (int i = 0; i < N; i++) {
        o[i] = make_layer('a');
        parent[i] = -1;
    }
    for (int step = 0; step < 20000; step++) {
        int c = (int)(random_bits() % N);
        int p = (int)(random_bits() % N);
        int kind = (int)(random_bits() % 8);
        if (kind == 0) {
            ca_layer_remove(&o[c]->layer);
            parent[c] = -1;
        }
        else {
            bool inside = false;
            for (int i = p; i >= 0; i = parent[i])
                inside = inside || i == c;
            enum ca_status status;
            if (kind == 1) {
                struct ca_layer *old = o[p]->layer.mask;
                status = ca_layer_set_mask(&o[p]->layer, &o[c]->layer);
                for (int i = 0; i < N && status == CA_OK; i++) {
                    if (&o[i]->layer == old)
                        parent[i] = -1;
                }
            }
            else {
                status = ca_layer_insert(&o[p]->layer, &o[c]->layer, random_bits() % 6);
            }
            CHECK((status == CA_INVALID) == inside);
            if (!inside)
                parent[c] = p;
        }
        size_t places = 0;
        bool right = true;
        for (int i = 0; i < N; i++) {
            const struct ca_layer *want = parent[i] < 0 ? NULL : &o[parent[i]]->layer;
            right = right && o[i]->layer.parent == want && o[i]->count == (want ? 2 : 1);
            places += o[i]->layer.child_count + (o[i]->layer.mask != NULL);
            places -= want != NULL;
        }
        CHECK(right && places == 0);
    }
    for (int i = 0; i < N; i++)
        let_go(o[i]);
    clean();
}

// A commit shows what came into a hosted tree; leaving it hides at once.
static void shown_trees(void)
{
    struct object *root = make_box('r', 0, 0, 9, 9), *a = make_box('a', 0, 0, 9, 9);
    struct object *b = make_box('b', 0, 0, 9, 9), *m = make_box('m', 0, 0, 9, 9);
    ca_layer_insert(&a->layer, &b->layer, 0);
    ca_layer_set_mask(&b->layer, &m->layer);
    ca_layer_insert(&root->layer, &a->layer, 0);
    ca_reserve(&main_thread);
    ca_mark(&main_thread, &root->layer, CA_P_SUBLAYERS);
    ca_flush(&main_thread, 1);
    CHECK(!root->layer.shown && !a->layer.shown);
    ca_layer_set_hosted(&root->layer, true);
    CHECK(!a->layer.shown);
    ca_reserve(&main_thread);
    ca_mark(&main_thread, &root->layer, CA_P_SUBLAYERS);
    ca_flush(&main_thread, 2);
    CHECK(root->layer.shown && a->layer.shown && b->layer.shown && m->layer.shown);
    ca_layer_remove(&a->layer);
    CHECK(root->layer.shown && !a->layer.shown && !b->layer.shown && !m->layer.shown);
    ca_layer_insert(&root->layer, &a->layer, 0);
    CHECK(!a->layer.shown);
    ca_reserve(&main_thread);
    ca_mark(&main_thread, &root->layer, CA_P_SUBLAYERS);
    ca_flush(&main_thread, 3);
    CHECK(m->layer.shown);
    ca_layer_set_hosted(&root->layer, false);
    CHECK(!root->layer.shown && !m->layer.shown);
    let_go(m);
    let_go(b);
    let_go(a);
    let_go(root);
    clean();
}

static jmp_buf out;
static struct object *cut;

static void leave_for_good(struct object *self)
{
    self->on_layout = NULL;
    ca_begin(&main_thread);
    longjmp(out, 1);
}

static void cut_off(struct object *self)
{
    (void)self;
    ca_layer_remove(&cut->layer);
}

// Layers that go away, and calls that do not come back, while others are laid out.
static void interrupted(void)
{
    struct object *a = make_layer('a'), *b = make_layer('b'), *c = make_layer('c');
    ca_layer_insert(&a->layer, &b->layer, 0);
    ca_layer_insert(&b->layer, &c->layer, 0);
    a->leaving = true;
    ca_set_needs_layout(&main_thread, &a->layer);
    ca_set_needs_display(&main_thread, &a->layer);
    ca_set_needs_layout(&main_thread, &c->layer);
    ca_layout_if_needed(&c->layer);
    CHECK(noted("A-Lc"));
    ca_set_needs_layout(&main_thread, &a->layer);
    ca_set_needs_layout(&main_thread, &c->layer);
    ca_flush(&main_thread, 0);
    CHECK(noted("LcSaSc"));
    a->leaving = false;

    // Out of a commit, a flush, and a layout that was asked for.
    for (int way = 0; way < 3; way++) {
        c->on_layout = leave_for_good;
        if (way == 0)
            ca_begin(&main_thread);
        ca_set_needs_layout(&main_thread, &c->layer);
        change(b, way == 0 ? 0.5 : 1.0 / (way + 2));
        if (setjmp(out) == 0) {
            if (way == 0)
                ca_commit(&main_thread, 0);
            else if (way == 1)
                ca_flush(&main_thread, 0);
            else
                ca_layout_if_needed(&c->layer);
            CHECK(false);
        }
        ca_abandon(&main_thread);
        if (way == 2)
            ca_commit(&main_thread, 0);
        CHECK(!main_thread.committing && main_thread.implicit && main_thread.depth == 1);
        CHECK(noted(way == 0 ? "LcA-" : "A-Lc"));
        ca_flush(&main_thread, 0);
        CHECK(noted("ScSb") && main_thread.depth == 0);
    }

    // The whole path to the layer goes while it is laid out.
    cut = b;
    c->on_layout = cut_off;
    let_go(b);
    ca_set_needs_layout(&main_thread, &c->layer);
    let_go(c);
    ca_layout_if_needed(&a->layer);
    CHECK(noted("A-Lc"));
    CHECK(a->layer.child_count == 0);
    let_go(a);
    clean();
}

int main(void)
{
    main_thread.host = &host;
    properties();
    tree();
    geometry();
    hits();
    shown_trees();
    transactions();
    copies();
    animations();
    no_memory();
    interrupted();
    random_commits();
    random_trees();
    return finish("quartzcore_model");
}
