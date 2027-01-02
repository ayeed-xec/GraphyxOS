// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host checks for the window scene, against ws_scene.h and the spec claims it serves.

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ws_region.h"
#include "ws_scene.h"

static unsigned long alloc_calls;
static unsigned long alloc_fail_at = ~0UL;
static size_t alloc_bytes;
static unsigned long long scene_work;
#define WS_WORK(n) (scene_work += (unsigned long long)(n))

static void *test_malloc(size_t size);
static void *test_realloc(void *ptr, size_t size);

// ws_scene.c and ws_region.c are compiled here with their allocators renamed so a
// chosen allocation can fail.
#define malloc test_malloc
#define realloc test_realloc
#include "ws_book.c"
#include "ws_cover.c"
#include "ws_region.c"
#include "ws_scene.c"
#undef malloc
#undef realloc

static void *test_malloc(size_t size)
{
    unsigned long call = alloc_calls++;
    if (call == alloc_fail_at)
        return NULL;
    alloc_bytes += size;
    return malloc(size);
}

static void *test_realloc(void *ptr, size_t size)
{
    unsigned long call = alloc_calls++;
    if (call == alloc_fail_at)
        return NULL;
    alloc_bytes += size;
    return realloc(ptr, size);
}

#if !defined(SCENE_FUZZ) && !defined(SCENE_FUZZ_STANDALONE)
static unsigned long checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

#define CMP_X0 (-64)
#define CMP_X1 160
#define CMP_Y0 (-64)
#define CMP_Y1 160

static const struct ws_rect D1 = {0, 0, 16, 12};
static const struct ws_rect D2 = {0, 0, 200, 200};

static struct ws_rect R(int x, int y, int w, int h) {
    struct ws_rect r = {x, y, w, h};
    return r;
}

static struct ws_op
op_bounds(ws_window_id id, struct ws_rect r)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_BOUNDS;
    op.window = id;
    op.u.bounds = r;
    return op;
}

static struct ws_op op_level(ws_window_id id, int32_t level)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_LEVEL;
    op.window = id;
    op.u.level = level;
    return op;
}

static struct ws_op op_order(ws_window_id id, uint32_t place, ws_window_id relative)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_ORDER;
    op.window = id;
    op.u.order.place = place;
    op.u.order.relative = relative;
    return op;
}

static struct ws_op op_alpha(ws_window_id id, float alpha)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_ALPHA;
    op.window = id;
    op.u.alpha = alpha;
    return op;
}

static struct ws_op op_flags(ws_window_id id, uint32_t flags)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_FLAGS;
    op.window = id;
    op.u.flags = flags;
    return op;
}

static struct ws_op op_surface(ws_window_id id, uint32_t surface, uint32_t w, uint32_t h,
                               struct ws_rect damage)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_SURFACE;
    op.window = id;
    op.u.contents.surface = surface;
    op.u.contents.width = w;
    op.u.contents.height = h;
    op.u.contents.damage = damage;
    return op;
}

static struct ws_op op_destroy(ws_window_id id)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_DESTROY;
    op.window = id;
    return op;
}

static void ok(struct ws_scene *s, ws_client_id client, const struct ws_op *ops, size_t n)
{
    size_t failed = 123456;
    enum ws_status st = ws_scene_apply(s, client, ops, n, &failed);
    CHECK(st == WS_OK);
    if (st != WS_OK)
        fprintf(stderr, "client %u failed at %zu\n", (unsigned)client, failed);
}

static void ok1(struct ws_scene *s, ws_client_id client, struct ws_op op)
{
    ok(s, client, &op, 1);
}

static struct ws_scene *make_scene(uint32_t epoch, struct ws_rect display)
{
    struct ws_scene *s = ws_scene_create(epoch);
    CHECK(s != NULL);
    CHECK(ws_scene_set_displays(s, &display, 1) == WS_OK);
    return s;
}

static ws_window_id new_window(struct ws_scene *s, ws_client_id client, struct ws_rect bounds)
{
    ws_window_id id = 0;
    CHECK(ws_scene_window_create(s, client, &id) == WS_OK);
    struct ws_op ops[2] = {op_bounds(id, bounds), op_order(id, WS_PLACE_ABOVE, 0)};
    ok(s, client, ops, 2);
    return id;
}

static struct ws_region take(struct ws_scene *s)
{
    struct ws_region r = {0};
    CHECK(ws_scene_take_damage(s, &r) == WS_OK);
    return r;
}

static void free_region(struct ws_region *r)
{
    ws_region_free(r);
}

static void reset_damage(struct ws_scene *s)
{
    struct ws_region r = take(s);
    free_region(&r);
}

// Damage membership over a fixed box, compared with what `want` covers.
static void expect_damage(struct ws_scene *s, struct ws_rect want)
{
    struct ws_region r = take(s);
    for (int y = CMP_Y0; y < CMP_Y1; y++) {
        for (int x = CMP_X0; x < CMP_X1; x++) {
            bool got = ws_region_contains(&r, x, y);
            bool w = ws_rect_contains(want, x, y);
            if (got != w) {
                fprintf(stderr, "damage at (%d,%d): got %d want %d\n", x, y, (int)got, (int)w);
            }
            CHECK(got == w);
        }
    }
    free_region(&r);
}

static void no_damage_at(struct ws_scene *s, int line)
{
    struct ws_region r = take(s);
    if (r.count != 0)
        fprintf(stderr, "no_damage at %d: %zu rects, first %d,%d,%d,%d, all=%d\n", line, r.count,
                r.rects[0].x, r.rects[0].y, r.rects[0].width, r.rects[0].height,
                (int)s->damage_all);
    CHECK(r.count == 0);
    free_region(&r);
}
#define no_damage(s) no_damage_at((s), __LINE__)

static void expect_order(struct ws_scene *s, const ws_window_id *want, size_t n)
{
    const struct ws_window *w[64];
    size_t got = ws_scene_front_to_back(s, w, 64);
    CHECK(got == n);
    for (size_t i = 0; i < n && i < 64; i++) {
        CHECK(w[i] != NULL);
        if (w[i] == NULL)
            continue;
        if (w[i]->id != want[i])
            fprintf(stderr, "order[%zu] = %u want %u\n", i, (unsigned)w[i]->id, (unsigned)want[i]);
        CHECK(w[i]->id == want[i]);
    }
}

// What a frame does: visibility is found, and then its reports are taken.
static bool next_visibility(struct ws_scene *s, ws_window_id *window, bool *visible)
{
    ws_scene_update_visibility(s);
    return ws_scene_next_visibility(s, window, visible);
}

static const struct ws_window *find(struct ws_scene *s, ws_window_id id)
{
    ws_scene_update_visibility(s);
    const struct ws_window *w = ws_scene_find(s, id);
    CHECK(w != NULL);
    return w;
}

static bool same_region_cells(const struct ws_region *a, const struct ws_region *b)
{
    for (int y = CMP_Y0; y < CMP_Y1; y++)
        for (int x = CMP_X0; x < CMP_X1; x++)
            if (ws_region_contains(a, x, y) != ws_region_contains(b, x, y))
                return false;
    return true;
}

// Everything a caller can observe, plus pending damage and reports, read without
// consuming any of them.
static bool same_scene(const struct ws_scene *a, const struct ws_scene *b)
{
    if (a->epoch != b->epoch || a->next_count != b->next_count)
        return false;
    if (a->window_count != b->window_count)
        return false;
    if (a->display_count != b->display_count)
        return false;
    for (size_t i = 0; i < a->display_count; i++) {
        if (memcmp(&a->displays[i], &b->displays[i], sizeof a->displays[i]) != 0)
            return false;
    }
    if (a->damage_all != b->damage_all)
        return false;
    if (!a->damage_all && !same_region_cells(&a->damage, &b->damage))
        return false;
    if (a->order_count != b->order_count)
        return false;
    for (size_t i = 0; i < a->order_count && i < a->order_count; i++) {
        if (a->order[i] != b->order[i] || a->shown[i] != b->shown[i])
            return false;
    }
    if (a->release_count != b->release_count)
        return false;
    for (size_t i = 0; i < a->release_count; i++) {
        if (a->released[i].client != b->released[i].client ||
            a->released[i].surface != b->released[i].surface)
            return false;
    }
    for (size_t i = 0; i < a->window_count; i++) {
        const struct scene_window *x = &a->windows[i];
        size_t j = find_index(b, x->window.id);
        if (j == SIZE_MAX)
            return false;
        const struct scene_window *y = &b->windows[j];
        if (x->window.id != y->window.id || x->window.client != y->window.client ||
            memcmp(&x->window.bounds, &y->window.bounds, sizeof x->window.bounds) != 0 ||
            x->window.level != y->window.level || x->window.alpha != y->window.alpha ||
            x->window.flags != y->window.flags || x->window.on_screen != y->window.on_screen ||
            x->window.was_on_screen != y->window.was_on_screen ||
            x->window.visible != y->window.visible || x->window.surface != y->window.surface ||
            x->window.surface_width != y->window.surface_width ||
            x->window.surface_height != y->window.surface_height || x->reported != y->reported)
            return false;
    }
    return true;
}

static void test_numbers_and_epochs(void)
{
    CHECK(ws_scene_create(0) == NULL);
    CHECK(ws_scene_create(WS_EPOCH_MAX + 1) == NULL);
    struct ws_scene *s = make_scene(1, D1);
    CHECK(ws_scene_numbers_left(s) == (1u << WS_EPOCH_SHIFT) - 1);
    ws_window_id a = 0, b = 0, c = 0;
    CHECK(ws_scene_window_create(s, 5, &a) == WS_OK);
    CHECK(ws_scene_window_create(s, 5, &b) == WS_OK);
    CHECK(ws_scene_window_create(s, 9, &c) == WS_OK);
    CHECK(a == (((ws_window_id)1 << WS_EPOCH_SHIFT) | 1u));
    CHECK(b == (((ws_window_id)1 << WS_EPOCH_SHIFT) | 2u));
    CHECK(c == (((ws_window_id)1 << WS_EPOCH_SHIFT) | 3u));
    CHECK((a >> 31) == 0);
    CHECK(ws_scene_window_create(s, 5, NULL) == WS_OK);
    CHECK(ws_scene_numbers_left(s) == (1u << WS_EPOCH_SHIFT) - 5);
    ok(s, 5, &(struct ws_op){.kind = WS_OP_DESTROY, .window = a},
       1); // its number is not free again
    CHECK(ws_scene_numbers_left(s) == (1u << WS_EPOCH_SHIFT) - 5);
    struct ws_scene *s2 = ws_scene_create(WS_EPOCH_MAX);
    CHECK(s2 != NULL);
    ws_window_id top = 0;
    CHECK(ws_scene_window_create(s2, 1, &top) == WS_OK);
    CHECK(top == (((ws_window_id)WS_EPOCH_MAX << WS_EPOCH_SHIFT) | 1u));
    ws_scene_destroy(s2);

    // 4096 per client, restored ones included; another client is not held back.
    for (unsigned i = 0; i < WS_SCENE_MAX_WINDOWS_PER_CLIENT; i++) {
        ws_window_id id = 0;
        CHECK(ws_scene_window_create(s, 7, &id) == WS_OK);
    }
    ws_window_id over = 0;
    CHECK(ws_scene_window_create(s, 7, &over) == WS_ERR_LIMIT);
    ws_window_id other = 0;
    CHECK(ws_scene_window_create(s, 8, &other) == WS_OK);
    CHECK(other == (((ws_window_id)1 << WS_EPOCH_SHIFT) | (5u + WS_SCENE_MAX_WINDOWS_PER_CLIENT)));
    CHECK(ws_scene_window_restore(s, 7, ((ws_window_id)0 << 24) | 0) == WS_ERR_INVALID);
    ws_scene_destroy(s);
}

static void test_restore(void)
{
    struct ws_scene *s = make_scene(3, D1);
    ws_window_id a = 0, b = 0;
    CHECK(ws_scene_window_create(s, 1, &a) == WS_OK);
    CHECK(ws_scene_window_create(s, 1, &b) == WS_OK);
    // In use, by its owner or another: refused.
    CHECK(ws_scene_window_restore(s, 1, a) == WS_ERR_NOT_OWNER);
    CHECK(ws_scene_window_restore(s, 2, a) == WS_ERR_NOT_OWNER);
    // Never given out: count 0, epoch 0, a later epoch, this epoch above its count.
    CHECK(ws_scene_window_restore(s, 1, (3u << WS_EPOCH_SHIFT) | 0u) == WS_ERR_INVALID);
    CHECK(ws_scene_window_restore(s, 1, 1u) == WS_ERR_INVALID);
    CHECK(ws_scene_window_restore(s, 1, (4u << WS_EPOCH_SHIFT) | 1u) == WS_ERR_INVALID);
    CHECK(ws_scene_window_restore(s, 1, (3u << WS_EPOCH_SHIFT) | 3u) == WS_ERR_INVALID);
    CHECK(ws_scene_window_restore(s, 1, (3u << WS_EPOCH_SHIFT) | 2u) == WS_ERR_NOT_OWNER);
    // Destroy and bring it back: starts as a new window.
    CHECK(ws_scene_window_restore(s, 1, (1u << WS_EPOCH_SHIFT) | 77u) == WS_OK);
    const struct ws_window *old = find(s, (1u << WS_EPOCH_SHIFT) | 77u);
    CHECK(old->alpha == 1.0f && old->level == 0 && old->flags == 0 && !old->on_screen &&
          !old->was_on_screen && old->surface == 0 && old->bounds.width == 0);
    ok1(s, 1, op_destroy(a));
    CHECK(ws_scene_find(s, a) == NULL);
    CHECK(ws_scene_window_restore(s, 2, a) == WS_OK);
    const struct ws_window *back = find(s, a);
    CHECK(back->client == 2);
    CHECK(ws_scene_window_restore(s, 2, a) == WS_ERR_NOT_OWNER);
    // An earlier epoch is always a number that was given out once.
    struct ws_scene *later = make_scene(5, D1);
    CHECK(ws_scene_window_restore(later, 1, (4u << WS_EPOCH_SHIFT) | 999u) == WS_OK);
    CHECK(ws_scene_window_restore(later, 1, (5u << WS_EPOCH_SHIFT) | 1u) == WS_ERR_INVALID);
    ws_window_id fresh = 0;
    CHECK(ws_scene_window_create(later, 1, &fresh) == WS_OK);
    CHECK(fresh == ((5u << WS_EPOCH_SHIFT) | 1u));
    ws_scene_destroy(later);
    // Restored windows count toward the 4096 limit.
    for (unsigned i = 0; i < WS_SCENE_MAX_WINDOWS_PER_CLIENT; i++) {
        CHECK(ws_scene_window_restore(s, 3, (2u << WS_EPOCH_SHIFT) | (i + 1)) == WS_OK);
    }
    CHECK(ws_scene_window_restore(s, 3, (2u << WS_EPOCH_SHIFT) | 5000) == WS_ERR_LIMIT);
    ws_scene_destroy(s);
}

static void test_ordering_sequence(void)
{
    // ordering() in Tests/probes/windowserver/windows/main.m, without the child windows.
    struct ws_scene *s = make_scene(1, D2);
    ws_window_id A = 0, B = 0, C = 0;
    CHECK(ws_scene_window_create(s, 1, &A) == WS_OK);
    CHECK(ws_scene_window_create(s, 1, &B) == WS_OK);
    CHECK(ws_scene_window_create(s, 1, &C) == WS_OK);
    struct ws_rect ra = R(0, 0, 50, 50), rb = R(10, 10, 50, 50), rc = R(20, 20, 50, 50);
    struct ws_op setup[6] = {op_bounds(A, ra),
                             op_bounds(B, rb),
                             op_bounds(C, rc),
                             op_order(A, WS_PLACE_ABOVE, 0),
                             op_order(B, WS_PLACE_ABOVE, 0),
                             op_order(C, WS_PLACE_ABOVE, 0)};
    ok(s, 1, setup, 6);
    {
        ws_window_id want[] = {C, B, A};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_order(A, WS_PLACE_ABOVE, 0));
    {
        ws_window_id want[] = {A, C, B};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_order(A, WS_PLACE_BELOW, 0));
    {
        ws_window_id want[] = {C, B, A};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_order(C, WS_PLACE_BELOW, B));
    {
        ws_window_id want[] = {B, C, A};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_order(A, WS_PLACE_ABOVE, C));
    {
        ws_window_id want[] = {B, A, C};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_order(C, WS_PLACE_BELOW, A));
    {
        ws_window_id want[] = {B, A, C};
        expect_order(s, want, 3);
    }
    // C floating: level 3 is in front of level 0; the remembered place is unchanged.
    ok1(s, 1, op_level(C, 3));
    {
        ws_window_id want[] = {C, B, A};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_order(B, WS_PLACE_ABOVE, 0));
    {
        ws_window_id want[] = {C, B, A};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_level(C, 0));
    {
        ws_window_id want[] = {B, A, C};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_order(C, WS_PLACE_ABOVE, 0));
    {
        ws_window_id want[] = {C, B, A};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_level(C, 3));
    {
        ws_window_id want[] = {C, B, A};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_order(B, WS_PLACE_ABOVE, 0));
    {
        ws_window_id want[] = {C, B, A};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_level(C, 0));
    {
        ws_window_id want[] = {B, C, A};
        expect_order(s, want, 3);
    }
    // A out, then back in front.
    ok1(s, 1, op_order(A, WS_PLACE_OUT, 0));
    {
        ws_window_id want[] = {B, C};
        expect_order(s, want, 2);
    }
    CHECK(!find(s, A)->on_screen);
    ok1(s, 1, op_order(A, WS_PLACE_ABOVE, 0));
    {
        ws_window_id want[] = {A, B, C};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_order(B, WS_PLACE_BELOW, 0));
    {
        ws_window_id want[] = {A, C, B};
        expect_order(s, want, 3);
    }
    ok1(s, 1, op_order(B, WS_PLACE_ABOVE, 0));
    {
        ws_window_id want[] = {B, A, C};
        expect_order(s, want, 3);
    }
    ws_scene_destroy(s);
}

static void test_levels_and_order_rules(void)
{
    struct ws_scene *s = make_scene(1, D2);
    ws_window_id w[4] = {0};
    for (int i = 0; i < 4; i++)
        w[i] = new_window(s, 1, R(i * 10, 0, 8, 8));
    struct ws_op lv[4] = {op_level(w[0], INT32_MIN), op_level(w[1], INT32_MAX), op_level(w[2], 0),
                          op_level(w[3], 2147483630)};
    ok(s, 1, lv, 4);
    {
        ws_window_id want[] = {w[1], w[3], w[2], w[0]};
        expect_order(s, want, 4);
    }
    ok1(s, 1, op_level(w[1], INT32_MIN));
    {
        ws_window_id want[] = {w[3], w[2], w[1], w[0]};
        expect_order(s, want, 4);
    }
    reset_damage(s);

    // Rules of ORDER.
    ws_window_id other = new_window(s, 2, R(0, 40, 8, 8));
    reset_damage(s);
    // Self, unknown place, OUT with a relative: invalid.
    struct ws_op bad[3] = {op_order(w[0], WS_PLACE_ABOVE, w[0]), op_order(w[0], 9, 0),
                           op_order(w[0], WS_PLACE_OUT, w[1])};
    for (int i = 0; i < 3; i++) {
        size_t failed = 99;
        CHECK(ws_scene_apply(s, 1, &bad[i], 1, &failed) == WS_ERR_INVALID);
        CHECK(failed == 0);
    }
    ok1(s, 1, op_order(w[0], WS_PLACE_OUT, 0));
    reset_damage(s);
    // OUT of one already out does nothing, and makes no damage.
    ok1(s, 1, op_order(w[0], WS_PLACE_OUT, 0));
    no_damage(s);
    // One of the client's own windows that is off the screen as a relative: invalid.
    struct ws_op rel_out = op_order(w[1], WS_PLACE_ABOVE, w[0]);
    size_t failed = 99;
    CHECK(ws_scene_apply(s, 1, &rel_out, 1, &failed) == WS_ERR_INVALID && failed == 0);
    no_damage(s);
    // Put it back on screen.
    ok1(s, 1, op_order(w[0], WS_PLACE_ABOVE, 0));
    CHECK(find(s, w[0])->on_screen && find(s, w[0])->was_on_screen);
    reset_damage(s);

    // Another client's window: beside it while on screen; as with 0 when it is out.
    ok1(s, 1, op_order(w[2], WS_PLACE_ABOVE, other));
    {
        // Levels: other is 0 like w[2], w[1]/w[0] are min; w[3] is high.
        ws_window_id shown[] = {w[3], w[2], other, w[0], w[1]};
        expect_order(s, shown, 5);
    }
    // Another client's window that is off the screen: acts as 0.
    ok1(s, 2, op_order(other, WS_PLACE_OUT, 0));
    ok1(s, 1, op_order(w[2], WS_PLACE_BELOW, other));
    {
        ws_window_id want[] = {w[3], w[2], w[0], w[1]};
        expect_order(s, want, 4);
    }
    // Another client's window that is gone: acts as 0 (behind everything of level 0).
    ok1(s, 2, op_destroy(other));
    reset_damage(s);
    ok1(s, 1, op_order(w[0], WS_PLACE_ABOVE, other));
    {
        ws_window_id want[] = {w[3], w[2], w[0], w[1]};
        expect_order(s, want, 4);
    }
    // Relative moves across levels.
    ok1(s, 1, op_order(w[2], WS_PLACE_ABOVE, w[3]));
    {
        ws_window_id want[] = {w[3], w[2], w[0], w[1]};
        expect_order(s, want, 4);
    }
    ws_scene_destroy(s);
}

static void test_alpha_flags_and_shadow(void)
{
    struct ws_scene *s = make_scene(1, D2);
    ws_window_id back = new_window(s, 1, R(100, 100, 40, 40));
    reset_damage(s);

    // Opacity clamping and refusal.
    ok1(s, 1, op_alpha(back, 1.5f));
    CHECK(find(s, back)->alpha == 1.0f);
    ok1(s, 1, op_alpha(back, -1.0f));
    CHECK(find(s, back)->alpha == 0.0f);
    ok1(s, 1, op_alpha(back, 1.0f));
    struct ws_op bad = op_alpha(back, NAN);
    size_t failed = 0;
    CHECK(ws_scene_apply(s, 1, &bad, 1, &failed) == WS_ERR_INVALID && failed == 0);
    bad = op_alpha(back, INFINITY);
    CHECK(ws_scene_apply(s, 1, &bad, 1, &failed) == WS_ERR_INVALID && failed == 0);
    bad = op_alpha(back, -INFINITY);
    CHECK(ws_scene_apply(s, 1, &bad, 1, &failed) == WS_ERR_INVALID && failed == 0);
    reset_damage(s);

    // Unknown flags refused; known ones accepted.
    uint32_t bad_flags[3] = {0x10u, 0x100u, 0x80000000u};
    for (int i = 0; i < 3; i++) {
        bad = op_flags(back, bad_flags[i]);
        CHECK(ws_scene_apply(s, 1, &bad, 1, &failed) == WS_ERR_INVALID && failed == 0);
    }
    ok1(s, 1, op_flags(back, WS_WINDOW_OPAQUE | WS_WINDOW_SHADOW));
    reset_damage(s);
    ok1(s, 1, op_flags(back, WS_WINDOW_OPAQUE));
    reset_damage(s);

    // Shadow margin on whole-window changes, none for inner contents damage.
    ok1(s, 1, op_flags(back, WS_WINDOW_OPAQUE | WS_WINDOW_SHADOW));
    reset_damage(s);
    // SET_BOUNDS with shadow dirties old and new grown bounds.
    ok1(s, 1, op_bounds(back, R(110, 100, 40, 40)));
    {
        struct ws_region r = take(s);
        // Old grown 76..164, new grown 86..174: cells in both must be dirty.
        for (int y = 76; y < 164; y++)
            for (int x = 76; x < 164; x++)
                CHECK(ws_region_contains(&r, x, y));
        for (int y = 100; y < 140; y++)
            for (int x = 86; x < 174; x++)
                CHECK(ws_region_contains(&r, x, y));
        CHECK(!ws_region_contains(&r, 75, 100));
        CHECK(!ws_region_contains(&r, 174, 100));
        free_region(&r);
    }
    // First contents with shadow: whole bounds plus margin.
    ok1(s, 1, op_surface(back, 1, 4, 4, R(0, 0, 0, 0)));
    {
        struct ws_region r = take(s);
        for (int y = 100 - 24; y < 140 + 24; y++)
            for (int x = 110 - 24; x < 150 + 24; x++)
                CHECK(ws_region_contains(&r, x, y));
        CHECK(!ws_region_contains(&r, 110 - 25, 100));
        free_region(&r);
    }
    // Damage inside the contents: no shadow margin.
    ok1(s, 1, op_surface(back, 1, 4, 4, R(0, 0, 1, 1)));
    {
        struct ws_region r = take(s);
        // 40 points across 4 pixels: pixel (0,0) maps to 10x10 points at (110,100).
        for (int y = 100; y < 110; y++)
            for (int x = 110; x < 120; x++)
                CHECK(ws_region_contains(&r, x, y));
        CHECK(!ws_region_contains(&r, 109, 100));
        CHECK(!ws_region_contains(&r, 120, 100));
        CHECK(!ws_region_contains(&r, 110, 109 + 10));
        free_region(&r);
    }
    ws_scene_destroy(s);
}

static void test_sizes_and_positions(void)
{
    struct ws_scene *s = make_scene(1, D1);
    reset_damage(s);

    // 0x0 is a valid size; the window is on screen and never visible.
    ws_window_id zero = new_window(s, 1, R(5, 5, 0, 0));
    CHECK(find(s, zero)->on_screen && !find(s, zero)->visible);
    no_damage(s);

    // 20000x20000 at 100000: valid, on screen, off every display, nothing to draw.
    ws_window_id big = new_window(s, 1, R(100000, 100000, 20000, 20000));
    CHECK(find(s, big)->on_screen && find(s, big)->was_on_screen && !find(s, big)->visible);
    no_damage(s);

    // The largest valid position and size edges are accepted...
    ws_window_id edge = new_window(s, 1, R(WS_COORD_MAX, -WS_COORD_MAX, WS_SIZE_MAX, WS_SIZE_MAX));
    CHECK(find(s, edge)->on_screen);
    ws_window_id edge2 = new_window(s, 1, R(-WS_COORD_MAX, WS_COORD_MAX, 0, 1));
    CHECK(find(s, edge2)->on_screen);
    // ...and one past them is not.
    struct ws_rect bad[5] = {R(WS_COORD_MAX + 1, 0, 1, 1), R(-WS_COORD_MAX - 1, 0, 1, 1),
                             R(0, 0, WS_SIZE_MAX + 1, 1), R(0, 0, 1, -1),
                             R(0, WS_COORD_MAX + 1, 1, 1)};
    for (int i = 0; i < 5; i++) {
        struct ws_op op = op_bounds(zero, bad[i]);
        size_t failed = 99;
        CHECK(ws_scene_apply(s, 1, &op, 1, &failed) == WS_ERR_INVALID && failed == 0);
    }
    CHECK(find(s, zero)->bounds.width == 0);
    ws_scene_destroy(s);
}

static void test_cover_and_visibility(void)
{
    struct ws_scene *s = make_scene(1, D1);
    ws_window_id back = new_window(s, 1, R(0, 0, 8, 8));
    ws_window_id front = new_window(s, 1, R(0, 0, 8, 8));
    reset_damage(s);
    ok1(s, 1, op_flags(back, WS_WINDOW_OPAQUE));
    ok1(s, 1, op_surface(back, 1, 1, 1, R(0, 0, 0, 0)));
    ok1(s, 1, op_flags(front, WS_WINDOW_OPAQUE));
    ok1(s, 1, op_surface(front, 1, 1, 1, R(0, 0, 0, 0)));
    // New windows start reported not visible; front changed visible, back never was.
    CHECK(find(s, front)->visible && !find(s, back)->visible);
    ws_window_id w;
    bool v;
    CHECK(next_visibility(s, &w, &v) && w == front && v == true);
    CHECK(!next_visibility(s, &w, &v));

    // Partial cover leaves the back window visible.
    ok1(s, 1, op_bounds(front, R(0, 0, 4, 8)));
    CHECK(find(s, back)->visible);
    // Cover by a window without alpha 1, not opaque, or without contents does not count.
    ok1(s, 1, op_bounds(front, R(0, 0, 8, 8)));
    ok1(s, 1, op_alpha(front, 0.99f));
    CHECK(find(s, back)->visible);
    ok1(s, 1, op_alpha(front, 1.0f));
    CHECK(!find(s, back)->visible);
    ok1(s, 1, op_flags(front, 0));
    CHECK(find(s, back)->visible);
    ok1(s, 1, op_flags(front, WS_WINDOW_OPAQUE));
    ok1(s, 1, op_surface(front, 0, 0, 0, R(0, 0, 0, 0)));
    CHECK(find(s, back)->visible);
    // An ordered-out window covers nothing, and a transparent one does not either.
    ok1(s, 1, op_surface(front, 1, 1, 1, R(0, 0, 0, 0)));
    CHECK(!find(s, back)->visible);
    ok1(s, 1, op_order(front, WS_PLACE_OUT, 0));
    CHECK(find(s, back)->visible);
    ok1(s, 1, op_order(front, WS_PLACE_ABOVE, 0));
    CHECK(!find(s, back)->visible);
    // The front window itself is visible; a window off every display is not.
    CHECK(find(s, front)->visible);
    ok1(s, 1, op_bounds(front, R(50, 50, 8, 8)));
    CHECK(!find(s, front)->visible && find(s, back)->visible);

    // Reports: changed and changed back is not reported; on-screen before off-screen,
    // front to back, then the rest by number.
    // Drain what is pending so far.
    while (next_visibility(s, &w, &v))
        ;
    ok1(s, 1, op_alpha(front, 0.5f));
    ok1(s, 1, op_alpha(front, 1.0f));
    CHECK(!next_visibility(s, &w, &v));
    // On screen and covering back again: front true first (in front), then back false.
    ok1(s, 1, op_bounds(front, R(0, 0, 8, 8)));
    CHECK(next_visibility(s, &w, &v) && w == front && v == true);
    CHECK(next_visibility(s, &w, &v) && w == back && v == false);
    CHECK(!next_visibility(s, &w, &v));
    // Ordered out: back comes back (on screen first), and front is reported invisible.
    ok1(s, 1, op_order(front, WS_PLACE_OUT, 0));
    CHECK(next_visibility(s, &w, &v) && w == back && v == true);
    CHECK(next_visibility(s, &w, &v) && w == front && v == false);
    CHECK(!next_visibility(s, &w, &v));
    ws_window_id off2 = new_window(s, 2, R(100, 100, 2, 2));
    (void)off2;
    // Ordered back in front; front changed back to invisible when it left the screen.
    ok1(s, 1, op_order(front, WS_PLACE_ABOVE, 0));
    ok1(s, 1, op_bounds(front, R(0, 0, 4, 4)));
    ok1(s, 1, op_bounds(front, R(0, 0, 8, 8)));
    CHECK(find(s, front)->visible && !find(s, back)->visible);
    CHECK(next_visibility(s, &w, &v) && w == front && v == true);
    CHECK(next_visibility(s, &w, &v) && w == back && v == false);
    CHECK(!next_visibility(s, &w, &v));
    // Destroyed windows are never reported.
    ok1(s, 1, op_alpha(front, 0.5f));
    CHECK(find(s, back)->visible);
    ok1(s, 1, op_destroy(front));
    CHECK(next_visibility(s, &w, &v) && w == back && v == true);
    CHECK(!next_visibility(s, &w, &v));
    ws_scene_destroy(s);
}

static void test_cover_limit(void)
{
    // However many pieces are uncovered, the answer is exact.
    struct ws_rect big = R(0, 0, 3000, 2);
    struct ws_scene *s = make_scene(1, big);
    reset_damage(s);
    // A back window, a full cover in front of it, then 1025 thin strips in front.
    ws_window_id back = new_window(s, 1, R(0, 0, 3000, 2));
    ws_window_id cover = new_window(s, 1, R(0, 0, 3000, 2));
    struct ws_op f1 = op_flags(back, WS_WINDOW_OPAQUE), f2 = op_flags(cover, WS_WINDOW_OPAQUE);
    ok(s, 1, &f1, 1);
    ok(s, 1, &f2, 1);
    struct ws_op c1 = op_surface(back, 1, 1, 1, R(0, 0, 0, 0));
    struct ws_op c2 = op_surface(cover, 1, 1, 1, R(0, 0, 0, 0));
    ok(s, 1, &c1, 1);
    ok(s, 1, &c2, 1);
    for (int i = 0; i < 1025; i++) {
        ws_window_id strip = new_window(s, 1, R(2 * i + 1, 0, 1, 2));
        struct ws_op ops[3] = {op_flags(strip, WS_WINDOW_OPAQUE),
                               op_surface(strip, 1, 1, 1, R(0, 0, 0, 0)),
                               op_order(strip, WS_PLACE_ABOVE, 0)};
        ok(s, 1, ops, 3);
        CHECK(find(s, strip)->on_screen);
    }
    // The strips leave 1026 boxes uncovered.
    CHECK(!find(s, back)->visible);
    CHECK(find(s, cover)->visible);
    // Without memory nothing changes, and the next call looks again. A commit does not look at all.
    ok1(s, 1, op_alpha(cover, 0.5f));
    CHECK(!ws_scene_find(s, back)->visible);
    for (unsigned long k = 0; k < 2; k++) {
        alloc_fail_at = alloc_calls + k;
        CHECK(ws_scene_update_visibility(s) == WS_ERR_NO_MEMORY);
        alloc_fail_at = ~0UL;
        CHECK(!ws_scene_find(s, back)->visible);
    }
    CHECK(ws_scene_update_visibility(s) == WS_OK && ws_scene_find(s, back)->visible);
    ws_scene_destroy(s);

    struct ws_scene *t = make_scene(1, big);
    reset_damage(t);
    ws_window_id tb = new_window(t, 1, R(0, 0, 3000, 2));
    ws_window_id tc = new_window(t, 1, R(0, 0, 3000, 2));
    struct ws_op tf1 = op_flags(tb, WS_WINDOW_OPAQUE), tf2 = op_flags(tc, WS_WINDOW_OPAQUE);
    ok(t, 1, &tf1, 1);
    ok(t, 1, &tf2, 1);
    ok(t, 1, &c1, 1);
    ok(t, 1, &c2, 1);
    for (int i = 0; i < 1022; i++) {
        ws_window_id strip = new_window(t, 1, R(2 * i + 1, 0, 1, 2));
        struct ws_op ops[3] = {op_flags(strip, WS_WINDOW_OPAQUE),
                               op_surface(strip, 1, 1, 1, R(0, 0, 0, 0)),
                               op_order(strip, WS_PLACE_ABOVE, 0)};
        ok(t, 1, ops, 3);
    }
    CHECK(find(t, tc)->visible);
    CHECK(!find(t, tb)->visible);
    ws_scene_destroy(t);
}

static void test_client_gone(void)
{
    struct ws_scene *s = make_scene(1, D1);
    ws_window_id a = new_window(s, 1, R(0, 0, 8, 8));
    ws_window_id b = new_window(s, 2, R(0, 0, 8, 8));
    ws_window_id c = new_window(s, 1, R(2, 2, 4, 4));
    ok1(s, 1, op_flags(a, WS_WINDOW_OPAQUE | WS_WINDOW_SHADOW));
    ok1(s, 1, op_surface(a, 11, 1, 1, R(0, 0, 0, 0)));
    ok1(s, 1, op_surface(c, 13, 1, 1, R(0, 0, 0, 0)));
    ok1(s, 2, op_surface(b, 12, 1, 1, R(0, 0, 0, 0)));
    ok1(s, 1, op_order(a, WS_PLACE_ABOVE, 0));
    // An unread release report for each client.
    ws_window_id extra1 = new_window(s, 1, R(10, 10, 2, 2));
    ws_window_id extra2 = new_window(s, 2, R(10, 10, 2, 2));
    ok1(s, 1, op_surface(extra1, 21, 1, 1, R(0, 0, 0, 0)));
    ok1(s, 2, op_surface(extra2, 22, 1, 1, R(0, 0, 0, 0)));
    ok1(s, 1, op_destroy(extra1));
    ok1(s, 2, op_destroy(extra2));
    CHECK(!find(s, b)->visible); // A, opaque, covers B
    while (next_visibility(s, NULL, NULL))
        ;
    reset_damage(s);

    ws_scene_client_gone(s, 1);
    CHECK(ws_scene_find(s, a) == NULL);
    CHECK(ws_scene_find(s, c) == NULL);
    CHECK(ws_scene_find(s, extra1) == NULL);
    CHECK(find(s, b) != NULL);
    CHECK(find(s, b)->visible);
    {
        ws_window_id want[] = {b};
        expect_order(s, want, 1);
    }
    // Damage covers A's grown bounds and C's bounds.
    {
        struct ws_region r = take(s);
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++)
                CHECK(ws_region_contains(&r, x, y));
        CHECK(ws_region_contains(&r, 2, 2));
        free_region(&r);
    }
    // Only client 2's release report is still there.
    ws_client_id cl = 0;
    uint32_t surf = 0;
    CHECK(ws_scene_next_released(s, &cl, &surf) && cl == 2 && surf == 22);
    CHECK(!ws_scene_next_released(s, &cl, &surf));
    // A's and C's surfaces (11, 13) were not reported.
    ws_window_id w;
    bool v;
    CHECK(next_visibility(s, &w, &v) && w == b && v == true);
    CHECK(!next_visibility(s, &w, &v));

    // A client that never had anything, and a NULL scene.
    ws_scene_client_gone(s, 99);
    ws_scene_client_gone(NULL, 1);
    ws_scene_destroy(s);
}

// The windows of the others stay, in their order, wherever those that go lie between them.
static void test_gone_between(void)
{
    enum { N = 7 };
    for (unsigned own = 0; own < 1u << N; own++) {
        struct ws_scene *s = make_scene(1, D2);
        ws_window_id ids[N], stay[N];
        size_t count = 0;
        const ws_window_id first = new_window(s, 2, R(0, 0, 5, 5));
        for (int i = 0; i < N; i++) {
            ids[i] = new_window(s, (own >> i & 1) != 0 ? 1 : 2, R(i, i, 5, 5));
            ok1(s, (own >> i & 1) != 0 ? 1 : 2, op_level(ids[i], i % 2));
        }
        ok1(s, 2, op_destroy(first)); // and the last one takes its place
        const struct ws_window *front[N];
        CHECK(ws_scene_front_to_back(s, front, N) == N);
        for (int i = 0; i < N; i++) {
            if (front[i]->client == 2)
                stay[count++] = front[i]->id;
        }
        ws_scene_client_gone(s, 1);
        expect_order(s, stay, count);
        ws_scene_client_gone(s, 2);
        CHECK(ws_scene_front_to_back(s, NULL, 0) == 0);
        ws_scene_destroy(s);
    }
}

static void test_surfaces_and_releases(void)
{
    struct ws_scene *s = make_scene(1, D1);
    ws_window_id a = new_window(s, 1, R(0, 0, 4, 4));
    ws_window_id b = new_window(s, 1, R(4, 0, 4, 4));
    ws_window_id o = new_window(s, 2, R(8, 0, 4, 4));
    reset_damage(s);

    // Same number, two clients: two surfaces.
    ok1(s, 1, op_surface(a, 7, 4, 4, R(0, 0, 4, 4)));
    ok1(s, 2, op_surface(o, 7, 4, 4, R(0, 0, 4, 4)));
    reset_damage(s);
    ws_client_id cl = 0;
    uint32_t surf = 0;
    CHECK(!ws_scene_next_released(s, &cl, &surf));
    ok1(s, 1, op_order(a, WS_PLACE_OUT, 0));
    // Ordered out keeps its contents (claim 37).
    CHECK(find(s, a)->surface == 7);
    ok1(s, 1, op_destroy(a));
    CHECK(ws_scene_next_released(s, &cl, &surf) && cl == 1 && surf == 7);
    CHECK(!ws_scene_next_released(s, &cl, &surf));
    reset_damage(s);

    // One surface on two windows: released when the last lets go.
    ws_window_id u = new_window(s, 1, R(0, 0, 4, 4));
    ok1(s, 1, op_surface(u, 8, 4, 4, R(0, 0, 0, 0)));
    ok1(s, 1, op_surface(b, 8, 4, 4, R(0, 0, 0, 0)));
    ok1(s, 1, op_surface(u, 0, 0, 0, R(0, 0, 0, 0)));
    CHECK(!ws_scene_next_released(s, &cl, &surf));
    ok1(s, 1, op_surface(b, 0, 0, 0, R(0, 0, 0, 0)));
    CHECK(ws_scene_next_released(s, &cl, &surf) && cl == 1 && surf == 8);
    CHECK(!ws_scene_next_released(s, &cl, &surf));

    // Setting the same surface again releases nothing.
    ok1(s, 1, op_surface(u, 9, 4, 4, R(0, 0, 0, 0)));
    ok1(s, 1, op_surface(u, 9, 4, 4, R(0, 0, 0, 0)));
    CHECK(!ws_scene_next_released(s, &cl, &surf));

    // One replaced twice in a commit: both old ones reported, in order.
    struct ws_op twice[2] = {op_surface(u, 10, 4, 4, R(0, 0, 0, 0)),
                             op_surface(u, 11, 4, 4, R(0, 0, 0, 0))};
    ok(s, 1, twice, 2);
    CHECK(ws_scene_next_released(s, &cl, &surf) && cl == 1 && surf == 9);
    CHECK(ws_scene_next_released(s, &cl, &surf) && cl == 1 && surf == 10);
    CHECK(!ws_scene_next_released(s, &cl, &surf));

    // Replaced within a commit by a surface that is then set back: only the middle one.
    struct ws_op round[2] = {op_surface(u, 12, 4, 4, R(0, 0, 0, 0)),
                             op_surface(u, 11, 4, 4, R(0, 0, 0, 0))};
    ok(s, 1, round, 2);
    CHECK(ws_scene_next_released(s, &cl, &surf) && cl == 1 && surf == 12);
    CHECK(!ws_scene_next_released(s, &cl, &surf));

    // An unread report is withdrawn when that surface is set again.
    ok1(s, 1, op_surface(u, 20, 4, 4, R(0, 0, 0, 0)));
    ok1(s, 1, op_surface(u, 21, 4, 4, R(0, 0, 0, 0)));
    ok1(s, 1, op_surface(u, 11, 4, 4, R(0, 0, 0, 0)));
    CHECK(find(s, u)->surface == 11);
    CHECK(ws_scene_next_released(s, &cl, &surf) && cl == 1 && surf == 20);
    CHECK(ws_scene_next_released(s, &cl, &surf) && cl == 1 && surf == 21);
    CHECK(!ws_scene_next_released(s, &cl, &surf));

    // A surface set and replaced within one commit is reported even though it was never
    // asked about before; a set one is not.
    ws_window_id c = new_window(s, 1, R(0, 4, 4, 4));
    struct ws_op fresh[2] = {op_surface(c, 14, 4, 4, R(0, 0, 0, 0)),
                             op_surface(c, 15, 4, 4, R(0, 0, 0, 0))};
    ok(s, 1, fresh, 2);
    CHECK(ws_scene_next_released(s, &cl, &surf) && cl == 1 && surf == 14);
    CHECK(!ws_scene_next_released(s, &cl, &surf));
    ws_scene_destroy(s);
}

static void test_surface_rules_and_damage(void)
{
    struct ws_scene *s = make_scene(1, D2);
    ws_window_id a = new_window(s, 1, R(10, 10, 100, 100));
    reset_damage(s);

    // Invalid surface ops.
    struct ws_op bad[10] = {
        op_surface(a, 1, 0, 4, R(0, 0, 0, 0)),  // zero side
        op_surface(a, 1, 4, 0, R(0, 0, 0, 0)),  // zero side
        op_surface(a, 0, 4, 4, R(0, 0, 0, 0)),  // 0 with other values
        op_surface(a, 0, 0, 0, R(1, 0, 0, 0)),  // 0 with a position
        op_surface(a, 1, 8, 8, R(0, 0, 9, 1)),  // outside
        op_surface(a, 1, 8, 8, R(0, 8, 1, 1)),  // outside
        op_surface(a, 1, 8, 8, R(0, 0, -1, 1)), // negative side
        op_surface(a, 1, 8, 8, R(-1, 0, 1, 1)), // negative position
        op_surface(a, 1, 8, 8, R(7, 7, 2, 1)),  // outside in 64 bits
        op_surface(a, 1, 8, 8, R(0, 0, 0, -2)), // negative side
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        size_t failed = 99;
        CHECK(ws_scene_apply(s, 1, &bad[i], 1, &failed) == WS_ERR_INVALID && failed == 0);
    }
    CHECK(find(s, a)->surface == 0);
    no_damage(s);

    // First contents: the whole window is dirty, not the margin (no shadow flag).
    ok1(s, 1, op_surface(a, 1, 8, 8, R(0, 0, 0, 0)));
    expect_damage(s, R(10, 10, 100, 100));

    // Damage in pixels maps to points outward. 8 pixels over 100 points: pixel (1,1)
    // covers x 12..25, y 12..25.
    ok1(s, 1, op_surface(a, 1, 8, 8, R(1, 1, 1, 1)));
    {
        struct ws_region r = take(s);
        for (int y = 22; y < 35; y++)
            for (int x = 22; x < 35; x++)
                CHECK(ws_region_contains(&r, x, y));
        CHECK(!ws_region_contains(&r, 21, 22));
        CHECK(!ws_region_contains(&r, 35, 22));
        CHECK(!ws_region_contains(&r, 22, 21));
        CHECK(!ws_region_contains(&r, 22, 35));
        free_region(&r);
    }
    // Outward at the far edge: pixel (7,7) reaches the window's right and bottom edges.
    ok1(s, 1, op_surface(a, 1, 8, 8, R(7, 7, 1, 1)));
    expect_damage(s, R(97, 97, 13, 13));
    // A zero side means no change, and is valid anywhere inside or outside.
    ok1(s, 1, op_surface(a, 1, 8, 8, R(0, 0, 0, 0)));
    no_damage(s);
    // Different surface with the same pixel size and explicit damage: only the damage.
    ok1(s, 1, op_surface(a, 2, 8, 8, R(0, 0, 1, 1)));
    expect_damage(s, R(10, 10, 13, 13));
    // Changed pixel size: the whole window.
    ok1(s, 1, op_surface(a, 2, 4, 4, R(0, 0, 0, 0)));
    expect_damage(s, R(10, 10, 100, 100));
    // Losing the contents: the whole window.
    ok1(s, 1, op_surface(a, 0, 0, 0, R(0, 0, 0, 0)));
    expect_damage(s, R(10, 10, 100, 100));
    // No contents to none: nothing.
    ok1(s, 1, op_surface(a, 0, 0, 0, R(0, 0, 0, 0)));
    no_damage(s);
    // With shadow, inner damage has no margin but whole-window changes do.
    ok1(s, 1, op_flags(a, WS_WINDOW_SHADOW));
    reset_damage(s);
    ok1(s, 1, op_surface(a, 1, 8, 8, R(0, 0, 0, 0)));
    expect_damage(s, R(0, 0, 134, 134)); // the grown bounds clipped to the display
    ok1(s, 1, op_surface(a, 1, 8, 8, R(0, 0, 1, 1)));
    expect_damage(s, R(10, 10, 13, 13));
    ws_scene_destroy(s);
}

static void test_displays(void)
{
    struct ws_scene *s = ws_scene_create(1);
    CHECK(s != NULL);
    reset_damage(s);
    struct ws_rect d[17];
    for (int i = 0; i < 17; i++)
        d[i] = R(i, 0, 1, 1);
    CHECK(ws_scene_set_displays(s, d, 17) == WS_ERR_LIMIT);
    CHECK(ws_scene_set_displays(s, d, 2) == WS_OK);
    CHECK(ws_scene_set_displays(s, NULL, 2) == WS_ERR_INVALID);
    struct ws_rect empty = R(0, 0, 0, 5), bad = R(0, 0, 1, -1);
    CHECK(ws_scene_set_displays(s, &empty, 1) == WS_ERR_INVALID);
    CHECK(ws_scene_set_displays(s, &bad, 1) == WS_ERR_INVALID);
    CHECK(ws_scene_set_displays(s, &D1, 1) == WS_OK);
    expect_damage(s, D1);
    // Setting the same displays again dirties all of them again.
    CHECK(ws_scene_set_displays(s, &D1, 1) == WS_OK);
    expect_damage(s, D1);
    // Forget damage elsewhere.
    ws_window_id w = new_window(s, 1, R(0, 0, 4, 4));
    CHECK(find(s, w)->visible);
    {
        ws_window_id v0;
        bool vis0;
        CHECK(next_visibility(s, &v0, &vis0) && v0 == w && vis0 == true);
    }
    reset_damage(s);
    CHECK(ws_scene_set_displays(s, &D1, 1) == WS_OK);
    expect_damage(s, D1);

    // Displays moved: visibility follows at once, and the new display is dirty.
    struct ws_rect far = R(100, 100, 10, 10);
    CHECK(ws_scene_set_displays(s, &far, 1) == WS_OK);
    CHECK(!find(s, w)->visible);
    expect_damage(s, far);
    ws_window_id v;
    bool vis;
    CHECK(next_visibility(s, &v, &vis) && v == w && vis == false);
    // Displays taken away: nothing visible, no damage.
    CHECK(ws_scene_set_displays(s, NULL, 0) == WS_OK);
    no_damage(s);
    // A failed set_displays leaves the scene as it was.
    struct ws_scene *twin = ws_scene_create(1);
    CHECK(twin != NULL);
    CHECK(ws_scene_set_displays(twin, &D1, 1) == WS_OK);
    CHECK(ws_scene_set_displays(twin, &D1, 1) == WS_OK);
    ws_window_id tw = 0;
    CHECK(ws_scene_window_create(twin, 1, &tw) == WS_OK);
    struct ws_op ops[2] = {op_bounds(tw, R(0, 0, 4, 4)), op_order(tw, WS_PLACE_ABOVE, 0)};
    ok(twin, 1, ops, 2);
    CHECK(ws_scene_set_displays(s, &D1, 1) == WS_OK);
    struct ws_op to[2] = {op_bounds(w, R(0, 0, 4, 4)), op_order(w, WS_PLACE_ABOVE, 0)};
    ok(s, 1, to, 2);
    // Both now equal as far as the state goes except the pending visibility of w.
    while (next_visibility(s, NULL, NULL))
        ;
    while (next_visibility(twin, NULL, NULL))
        ;
    reset_damage(s);
    reset_damage(twin);
    alloc_fail_at = alloc_calls;
    CHECK(ws_scene_set_displays(s, &far, 1) == WS_ERR_NO_MEMORY);
    alloc_fail_at = ~0UL;
    ws_scene_set_displays(s, &D1, 1);
    ws_scene_set_displays(twin, &D1, 1);
    reset_damage(s);
    reset_damage(twin);
    // Compare display count and windows directly, as pending visibility was consumed.
    CHECK(s->display_count == twin->display_count);
    CHECK(s->order_count == twin->order_count);
    CHECK(find(s, w)->visible == find(twin, tw)->visible);
    ws_scene_destroy(s);
    ws_scene_destroy(twin);
}

static void test_commit_rules(void)
{
    struct ws_scene *s = make_scene(1, D2);
    ws_window_id a = new_window(s, 1, R(0, 0, 20, 20));
    ws_window_id b = new_window(s, 1, R(30, 0, 20, 20));
    ws_window_id o = new_window(s, 2, R(60, 0, 20, 20));
    ok1(s, 1, op_surface(a, 1, 4, 4, R(0, 0, 0, 0)));
    ok1(s, 1, op_level(b, 5));
    reset_damage(s);
    while (next_visibility(s, NULL, NULL))
        ;
    ws_client_id cl = 0;
    uint32_t surf = 0;
    while (ws_scene_next_released(s, &cl, &surf))
        ;

    // Kind is checked before window existence.
    struct ws_op ops[4];
    size_t failed = 99;
    memset(&ops[0], 0, sizeof ops[0]);
    ops[0].kind = 99;
    ops[0].window = 12345;
    CHECK(ws_scene_apply(s, 1, ops, 1, &failed) == WS_ERR_INVALID && failed == 0);
    ops[0].kind = 0;
    ops[0].window = a;
    CHECK(ws_scene_apply(s, 1, ops, 1, &failed) == WS_ERR_INVALID && failed == 0);
    ops[0] = op_bounds(12345, R(0, 0, 1, 1));
    CHECK(ws_scene_apply(s, 1, ops, 1, &failed) == WS_ERR_NOT_FOUND && failed == 0);
    // Owner before values.
    ops[0] = op_bounds(o, R(0, 0, -1, 0));
    CHECK(ws_scene_apply(s, 1, ops, 1, &failed) == WS_ERR_NOT_OWNER && failed == 0);
    ops[0] = op_alpha(o, NAN);
    CHECK(ws_scene_apply(s, 1, ops, 1, &failed) == WS_ERR_NOT_OWNER && failed == 0);
    // NULL ops with a count, NULL scene.
    CHECK(ws_scene_apply(s, 1, NULL, 2, &failed) == WS_ERR_INVALID && failed == 0);
    CHECK(ws_scene_apply(NULL, 1, ops, 1, &failed) == WS_ERR_INVALID && failed == 0);
    failed = 777;
    CHECK(ws_scene_apply(s, 1, ops, 0, &failed) == WS_OK && failed == 777);

    // A failing change at each index: the whole commit changes nothing.
    enum ws_status want_status[11] = {WS_ERR_INVALID,   WS_ERR_NOT_FOUND, WS_ERR_NOT_OWNER,
                                      WS_ERR_INVALID,   WS_ERR_INVALID,   WS_ERR_INVALID,
                                      WS_ERR_INVALID,   WS_ERR_INVALID,   WS_ERR_NOT_OWNER,
                                      WS_ERR_NOT_OWNER, WS_ERR_NOT_OWNER};
    // bb is ordered out and owned by client 1, so ordering above it is invalid.
    struct ws_scene *base = make_scene(1, D2);
    ws_window_id ba = new_window(base, 1, R(0, 0, 20, 20));
    ws_window_id bb = new_window(base, 1, R(30, 0, 20, 20));
    ws_window_id bo = new_window(base, 2, R(60, 0, 20, 20));
    ok1(base, 1, op_surface(ba, 1, 4, 4, R(0, 0, 0, 0)));
    ok1(base, 1, op_level(bb, 5));
    ok1(base, 1, op_order(bb, WS_PLACE_OUT, 0));
    reset_damage(base);
    while (next_visibility(base, NULL, NULL))
        ;
    while (ws_scene_next_released(base, &cl, &surf))
        ;
    for (int which = 0; which < 11; which++) {
        for (int bad_at = 0; bad_at < 4; bad_at++) {
            struct ws_op bad;
            memset(&bad, 0, sizeof bad);
            switch (which) {
            case 0:
                bad.kind = 77;
                bad.window = ba;
                break;
            case 1:
                bad = op_alpha(99999, 0.5f);
                break;
            case 2:
                bad = op_alpha(bo, 0.5f);
                break;
            case 3:
                bad = op_bounds(ba, R(0, 0, WS_SIZE_MAX + 1, 1));
                break;
            case 4:
                bad = op_alpha(ba, NAN);
                break;
            case 5:
                bad = op_flags(ba, 0x40);
                break;
            case 6:
                bad = op_order(ba, WS_PLACE_ABOVE, bb);
                break;
            case 7:
                bad = op_surface(ba, 1, 4, 4, R(3, 0, 2, 1));
                break;
            case 8:
                bad = op_order(bo, WS_PLACE_ABOVE, 0);
                break;
            case 9:
                bad = op_surface(bo, 5, 4, 4, R(0, 0, 0, 0));
                break;
            case 10:
                bad = op_destroy(bo);
                break;
            }
            // A commit of good ops around the bad one at each position.
            struct ws_op commit[4];
            for (int k = 0; k < 4; k++) {
                if (k == bad_at) {
                    commit[k] = bad;
                }
                else if (k == 0) {
                    commit[k] = op_bounds(ba, R(2, 2, 22, 22));
                }
                else if (k == 1) {
                    commit[k] = op_surface(ba, 2, 4, 4, R(0, 0, 0, 0));
                }
                else if (k == 2) {
                    commit[k] = op_level(ba, 9);
                }
                else {
                    commit[k] = op_alpha(ba, 0.25f);
                }
            }
            struct ws_scene *twin = make_scene(1, D2);
            ws_window_id ta = new_window(twin, 1, R(0, 0, 20, 20));
            ws_window_id tb = new_window(twin, 1, R(30, 0, 20, 20));
            ws_window_id to = new_window(twin, 2, R(60, 0, 20, 20));
            ok1(twin, 1, op_surface(ta, 1, 4, 4, R(0, 0, 0, 0)));
            ok1(twin, 1, op_level(tb, 5));
            ok1(twin, 1, op_order(tb, WS_PLACE_OUT, 0));
            reset_damage(twin);
            while (next_visibility(twin, NULL, NULL))
                ;
            while (ws_scene_next_released(twin, &cl, &surf))
                ;
            (void)to;
            failed = 1234;
            enum ws_status st = ws_scene_apply(base, 1, commit, 4, &failed);
            CHECK(st == want_status[which]);
            CHECK(failed == (size_t)bad_at);
            CHECK(same_scene(base, twin));
            ws_scene_destroy(twin);
        }
    }
    ws_scene_destroy(base);

    // Destroy then use the same window: NOT_FOUND at the following op.
    ops[0] = op_destroy(a);
    ops[1] = op_alpha(a, 0.5f);
    struct ws_scene *t2 = make_scene(1, D2);
    ws_window_id xa = new_window(t2, 1, R(0, 0, 20, 20));
    ws_window_id xb = new_window(t2, 1, R(30, 0, 20, 20));
    ok1(t2, 1, op_surface(xa, 1, 4, 4, R(0, 0, 0, 0)));
    ok1(t2, 1, op_level(xb, 5));
    reset_damage(t2);
    while (next_visibility(t2, NULL, NULL))
        ;
    while (ws_scene_next_released(t2, &cl, &surf))
        ;
    struct ws_op d1[2] = {op_destroy(xa), op_alpha(xa, 0.5f)};
    struct ws_scene *t3 = make_scene(1, D2);
    ws_window_id ya = new_window(t3, 1, R(0, 0, 20, 20));
    ws_window_id yb = new_window(t3, 1, R(30, 0, 20, 20));
    ok1(t3, 1, op_surface(ya, 1, 4, 4, R(0, 0, 0, 0)));
    ok1(t3, 1, op_level(yb, 5));
    reset_damage(t3);
    while (next_visibility(t3, NULL, NULL))
        ;
    while (ws_scene_next_released(t3, &cl, &surf))
        ;
    failed = 0;
    CHECK(ws_scene_apply(t2, 1, d1, 2, &failed) == WS_ERR_NOT_FOUND && failed == 1);
    CHECK(find(t2, xa) != NULL); // not destroyed
    CHECK(same_scene(t2, t3));
    ws_scene_destroy(t2);
    ws_scene_destroy(t3);

    // No-op changes make no damage.
    struct ws_scene *t4 = make_scene(1, D2);
    ws_window_id z = new_window(t4, 1, R(0, 0, 20, 20));
    ok1(t4, 1, op_surface(z, 1, 4, 4, R(0, 0, 0, 0)));
    reset_damage(t4);
    struct ws_op same[5] = {op_bounds(z, R(0, 0, 20, 20)), op_level(z, 0), op_alpha(z, 1.0f),
                            op_flags(z, 0), op_order(z, WS_PLACE_ABOVE, 0)};
    ok(t4, 1, same, 5);
    no_damage(t4);
    ws_scene_destroy(t4);
    ws_scene_destroy(s);
}

static void test_alloc_failures(void)
{
    struct ws_op commit[6];
    struct ws_scene *probe = make_scene(1, D2);
    ws_window_id pa = new_window(probe, 1, R(0, 0, 20, 20));
    ws_window_id pb = new_window(probe, 1, R(30, 0, 20, 20));
    ok1(probe, 1, op_surface(pa, 1, 4, 4, R(0, 0, 0, 0)));
    ok1(probe, 1, op_surface(pb, 2, 4, 4, R(0, 0, 0, 0)));
    reset_damage(probe);
    while (next_visibility(probe, NULL, NULL))
        ;
    while (ws_scene_next_released(probe, NULL, NULL))
        ;
    commit[0] = op_surface(pa, 3, 8, 8, R(0, 0, 0, 0));
    commit[1] = op_bounds(pa, R(5, 5, 30, 30));
    commit[2] = op_level(pb, 7);
    commit[3] = op_order(pb, WS_PLACE_ABOVE, 0);
    commit[4] = op_surface(pa, 4, 8, 8, R(0, 0, 0, 0));
    commit[5] = op_destroy(pb);
    alloc_calls = 0;
    alloc_fail_at = ~0UL;
    ok(probe, 1, commit, 6);

    unsigned long total = alloc_calls;
    CHECK(total > 0);
    bool saw_failure = false;
    for (unsigned long k = 0; k < total; k++) {
        struct ws_scene *a = make_scene(1, D2);
        ws_window_id a1 = new_window(a, 1, R(0, 0, 20, 20));
        ws_window_id a2 = new_window(a, 1, R(30, 0, 20, 20));
        ok1(a, 1, op_surface(a1, 1, 4, 4, R(0, 0, 0, 0)));
        ok1(a, 1, op_surface(a2, 2, 4, 4, R(0, 0, 0, 0)));
        reset_damage(a);
        struct ws_scene *b = make_scene(1, D2);
        ws_window_id b1 = new_window(b, 1, R(0, 0, 20, 20));
        ws_window_id b2 = new_window(b, 1, R(30, 0, 20, 20));
        ok1(b, 1, op_surface(b1, 1, 4, 4, R(0, 0, 0, 0)));
        ok1(b, 1, op_surface(b2, 2, 4, 4, R(0, 0, 0, 0)));
        reset_damage(b);
        size_t failed = 999;
        alloc_calls = 0;
        alloc_fail_at = k;
        enum ws_status st = ws_scene_apply(a, 1, commit, 6, &failed);
        alloc_fail_at = ~0UL;
        if (st == WS_ERR_NO_MEMORY) {
            saw_failure = true;
            CHECK(failed == 0);
            CHECK(same_scene(a, b));
        }
        else {
            CHECK(st == WS_OK);
            CHECK(same_scene(a, probe));
        }
        ws_scene_destroy(a);
        ws_scene_destroy(b);
    }
    CHECK(saw_failure);
    ws_scene_destroy(probe);
}

// Waiting damage and reports, and windows of others before, between and behind those of the commit.
static struct ws_scene *undo_scene(ws_window_id own[6])
{
    struct ws_scene *s = make_scene(1, D2);
    for (int i = 0; i < 6; i++) {
        ws_window_id other = new_window(s, 2, R(i * 10, 50, 20, 20));
        ok1(s, 2, op_surface(other, (uint32_t)i + 1, 4, 4, R(0, 0, 0, 0)));
        own[i] = new_window(s, 1, R(i * 10, 0, 20, 20));
        ok1(s, 1, op_surface(own[i], (uint32_t)i + 1, 4, 4, R(0, 0, 0, 0)));
    }
    ok1(s, 1, op_order(own[1], WS_PLACE_OUT, 0));
    ok1(s, 1, op_surface(own[5], 1, 4, 4, R(0, 0, 0, 0))); // surface 6 waits to be reported
    CHECK(s->release_count == 1 && s->damage.count > 0);
    return s;
}

// A commit that fails at any op, or for want of memory at any point, changes nothing.
static void test_undo(void)
{
    ws_window_id own[6], same[6];
    struct ws_scene *s = undo_scene(own), *before = undo_scene(same);
    const struct ws_op commit[] = {
        op_surface(own[0], 6, 8, 8, R(0, 0, 0, 0)),
        op_destroy(own[1]),
        op_bounds(own[2], R(3, 3, 9, 9)),
        op_level(own[3], 5),
        op_order(own[4], WS_PLACE_BELOW, 0),
        op_destroy(own[2]),
        op_alpha(own[4], 0.5f),
        op_surface(own[0], 0, 0, 0, R(0, 0, 0, 0)),
        op_flags(own[3], WS_WINDOW_SHADOW),
        op_destroy(own[5]),
        op_order(own[0], WS_PLACE_ABOVE, own[3]),
    };
    enum { OPS = sizeof commit / sizeof commit[0] };
    struct ws_op broken[OPS + 1];
    memcpy(broken, commit, sizeof commit);
    for (size_t n = 0; n <= OPS; n++) {
        size_t failed = 999;
        broken[n] = op_destroy(own[2]);
        broken[n].window = 12345;
        CHECK(ws_scene_apply(s, 1, broken, n + 1, &failed) == WS_ERR_NOT_FOUND && failed == n);
        CHECK(same_scene(s, before));
        if (n < OPS)
            broken[n] = commit[n];
    }
    // The destroyed window is gone for the rest of its commit, also as a relative.
    const struct ws_op again[] = {op_destroy(own[2]), op_bounds(own[2], R(0, 0, 1, 1))};
    size_t at = 999;
    CHECK(ws_scene_apply(s, 1, again, 2, &at) == WS_ERR_NOT_FOUND && at == 1);
    CHECK(same_scene(s, before));
    unsigned long k = 0;
    for (enum ws_status status = WS_ERR_NO_MEMORY; status != WS_OK; k++) {
        alloc_calls = 0;
        alloc_fail_at = k;
        status = ws_scene_apply(s, 1, commit, OPS, NULL);
        alloc_fail_at = ~0UL;
        CHECK(status == WS_OK || (status == WS_ERR_NO_MEMORY && same_scene(s, before)));
    }
    CHECK(k > 5);
    ok(before, 1, commit, OPS);
    CHECK(same_scene(s, before));
    ws_scene_client_gone(s, 2);
    ws_scene_client_gone(before, 2);
    CHECK(same_scene(s, before) && s->window_count == 3 && s->clients.count == 1);
    ws_scene_client_gone(s, 1);
    CHECK(s->window_count == 0 && s->order_count == 0 && s->contents_count == 0 &&
          s->clients.count == 0);
    ws_scene_destroy(s);
    ws_scene_destroy(before);
}

// A commit or a client exit touching many disjoint places keeps the damage
// region bounded while it is collected, and still covers every changed place.
static void test_damage_bounded(void)
{
    static const struct ws_rect big = {0, 0, 400, 300};
    struct ws_scene *s = make_scene(1, big);
    ws_client_id client = 3;
    enum { ROWS = 64, COLS = 64 };
    ws_window_id ids[ROWS + COLS];
    struct ws_op ops[(ROWS + COLS) * 2];

    for (int i = 0; i < ROWS + COLS; i++) {
        ids[i] = 0;
        CHECK(ws_scene_window_create(s, client, &ids[i]) == WS_OK);
    }
    for (int i = 0; i < ROWS; i++)
        ops[i] = op_bounds(ids[i], R(0, i * 3, 400, 1));
    for (int i = 0; i < COLS; i++)
        ops[ROWS + i] = op_bounds(ids[ROWS + i], R(i * 3, 0, 1, 190));
    ok(s, client, ops, ROWS + COLS);
    CHECK(s->damage.count <= WS_DAMAGE_LIMIT);

    for (int i = 0; i < ROWS + COLS; i++)
        ops[i] = op_order(ids[i], WS_PLACE_ABOVE, 0);
    ok(s, client, ops, ROWS + COLS);
    CHECK(s->damage.count <= WS_DAMAGE_LIMIT);
    struct ws_region r = take(s);
    CHECK(r.count <= WS_DAMAGE_LIMIT);
    for (int i = 0; i < ROWS; i++) {
        CHECK(ws_region_contains(&r, 0, i * 3));
        CHECK(ws_region_contains(&r, 399, i * 3));
    }
    for (int i = 0; i < COLS; i++) {
        CHECK(ws_region_contains(&r, i * 3, 0));
        CHECK(ws_region_contains(&r, i * 3, 189));
    }
    free_region(&r);

    enum { GONE = 150 };
    struct ws_op gops[GONE * 2];
    for (int i = 0; i < GONE; i++) {
        ws_window_id gid = 0;
        CHECK(ws_scene_window_create(s, 2, &gid) == WS_OK);
        gops[2 * i] = op_bounds(gid, R((i % 15) * 20, (i / 15) * 20, 5, 5));
        gops[2 * i + 1] = op_order(gid, WS_PLACE_ABOVE, 0);
    }
    ok(s, 2, gops, GONE * 2);
    reset_damage(s);
    ws_scene_client_gone(s, 2);
    CHECK(s->damage.count <= WS_DAMAGE_LIMIT);
    CHECK(s->damage.count > 0);
    struct ws_region g = take(s);
    CHECK(g.count <= WS_DAMAGE_LIMIT);
    for (int i = 0; i < GONE; i++)
        CHECK(ws_region_contains(&g, (i % 15) * 20 + 2, (i / 15) * 20 + 2));
    free_region(&g);
    ws_scene_destroy(s);
}

// A window that is not on screen makes no damage, and one that is ordered in or out
// during a commit follows the on-screen state at each op.
static void test_offscreen_damage(void)
{
    struct ws_scene *s = make_scene(1, D2);
    ws_client_id cl = 1;
    ws_window_id a = 0, b = 0;
    reset_damage(s);
    CHECK(ws_scene_window_create(s, cl, &a) == WS_OK);
    struct ws_op off[7] = {op_bounds(a, R(10, 10, 20, 20)),
                           op_level(a, 3),
                           op_alpha(a, 0.5f),
                           op_flags(a, WS_WINDOW_OPAQUE),
                           op_surface(a, 1, 4, 4, R(0, 0, 4, 4)),
                           op_level(a, 2),
                           op_bounds(a, R(12, 12, 5, 5))};
    ok(s, cl, off, 7);
    no_damage(s);
    ok1(s, cl, op_destroy(a));
    no_damage(s);

    CHECK(ws_scene_window_create(s, cl, &b) == WS_OK);
    struct ws_op on[2] = {op_bounds(b, R(10, 10, 20, 20)), op_order(b, WS_PLACE_ABOVE, 0)};
    ok(s, cl, on, 2);
    expect_damage(s, R(10, 10, 20, 20));

    // On screen: bounds and alpha changes dirty it; ORDER OUT dirties its place and
    // the changes after it in the same commit are silent.
    struct ws_op leave[4] = {op_bounds(b, R(40, 40, 10, 10)), op_alpha(b, 0.25f),
                             op_order(b, WS_PLACE_OUT, 0), op_bounds(b, R(50, 50, 10, 10))};
    ok(s, cl, leave, 4);
    struct ws_region r = take(s);
    CHECK(ws_region_contains(&r, 10, 10));
    CHECK(ws_region_contains(&r, 29, 29));
    CHECK(ws_region_contains(&r, 45, 45));
    CHECK(!ws_region_contains(&r, 55, 55));
    free_region(&r);

    // Off screen bounds change is silent, ordering in dirties the bounds it has
    // then, and the change after that is on screen again.
    struct ws_op back[3] = {op_bounds(b, R(70, 70, 10, 10)), op_order(b, WS_PLACE_ABOVE, 0),
                            op_bounds(b, R(80, 80, 10, 10))};
    ok(s, cl, back, 3);
    r = take(s);
    CHECK(!ws_region_contains(&r, 50, 50));
    CHECK(ws_region_contains(&r, 70, 70));
    CHECK(ws_region_contains(&r, 75, 75));
    CHECK(ws_region_contains(&r, 85, 85));
    CHECK(!ws_region_contains(&r, 85, 75));
    CHECK(!ws_region_contains(&r, 75, 85));
    free_region(&r);

    ok1(s, cl, op_destroy(b));
    r = take(s);
    CHECK(ws_region_contains(&r, 85, 85));
    free_region(&r);

    // A client that exits dirties only its on-screen windows.
    ws_window_id c = 0, d = 0;
    CHECK(ws_scene_window_create(s, 2, &c) == WS_OK);
    CHECK(ws_scene_window_create(s, 2, &d) == WS_OK);
    struct ws_op two[3] = {op_bounds(c, R(100, 20, 10, 10)), op_bounds(d, R(100, 60, 10, 10)),
                           op_order(d, WS_PLACE_ABOVE, 0)};
    ok(s, 2, two, 3);
    reset_damage(s);
    ws_scene_client_gone(s, 2);
    r = take(s);
    CHECK(!ws_region_contains(&r, 105, 25));
    CHECK(ws_region_contains(&r, 105, 65));
    free_region(&r);
    ws_scene_destroy(s);
}

// Draining visibility reports walks the scene a bounded number of times, with a
// resume cursor and an id lookup, instead of rescanning from the start for each one.
static void test_visibility_drain_work(void)
{
    static const struct ws_rect big = {0, 0, 200, 200};
    struct ws_scene *s = make_scene(1, big);
    enum { N = 1024 };
    ws_window_id ids[N];
    static struct ws_op ops[N * 2];

    for (int i = 0; i < N; i++) {
        ids[i] = 0;
        CHECK(ws_scene_window_create(s, 1, &ids[i]) == WS_OK);
        ops[2 * i] = op_bounds(ids[i], R((i % 32) * 6, (i / 32) * 6, 1, 1));
        ops[2 * i + 1] = op_order(ids[i], WS_PLACE_ABOVE, 0);
    }
    ok(s, 1, ops, N * 2);
    reset_damage(s);

    scene_work = 0;
    size_t reports = 0;
    ws_window_id id = 0;
    bool vis = false;
    while (next_visibility(s, &id, &vis)) {
        CHECK(vis);
        if (reports == 0)
            CHECK(id == ids[N - 1]);
        reports++;
    }
    CHECK(reports == N);
    CHECK(scene_work >= reports);
    CHECK(scene_work <= (unsigned long long)(N + reports) * 16);

    // Those off screen are as cheap, also when windows are made, come back and go in between.
    for (int i = 0; i < N; i++)
        ops[i] = op_order(ids[i], WS_PLACE_OUT, 0);
    ok(s, 1, ops, N);
    CHECK(ws_scene_update_visibility(s) == WS_OK);
    scene_work = 0;
    reports = 0;
    static bool told[N];
    ws_window_id made = 0;
    while (ws_scene_next_visibility(s, &id, &vis)) {
        CHECK(!vis);
        size_t at = 0;
        while (at < N && ids[at] != id)
            at++;
        CHECK(at < N && !told[at]);
        told[at] = true;
        reports++;
        if (reports % 100 == 1)
            CHECK(ws_scene_window_create(s, 2, &made) == WS_OK);
        if (reports == 500)
            CHECK(ws_scene_window_restore(s, 2, made + 1) == WS_ERR_INVALID);
    }
    CHECK(reports == N);
    CHECK(scene_work <= (unsigned long long)(N + reports) * 16);
    // One that goes before its report has none.
    ok1(s, 1, op_order(ids[7], WS_PLACE_ABOVE, 0));
    CHECK(ws_scene_update_visibility(s) == WS_OK);
    ws_scene_client_gone(s, 1);
    CHECK(!ws_scene_next_visibility(s, &id, &vis));
    ws_scene_destroy(s);
}

// A commit on a scene full of one client's windows costs work in proportion to
// n log n, not n squared: the shown list holds window indices and is merge sorted,
// and window numbers are found through the id table.
static void test_commit_work(void)
{
    static const struct ws_rect big = {0, 0, 200, 200};
    enum { N = 4096 };
    static ws_window_id ids[N];
    static struct ws_op ops[N];
    struct ws_scene *s = make_scene(1, big);
    for (int i = 0; i < N; i++) {
        ids[i] = 0;
        CHECK(ws_scene_window_create(s, 1, &ids[i]) == WS_OK);
        ops[i] = op_bounds(ids[i], R((i % 64) * 3, (i / 64) * 3, 1, 1));
    }
    ok(s, 1, ops, N);
    for (int i = 0; i < N; i++)
        ops[i] = op_order(ids[i], WS_PLACE_ABOVE, 0);
    ok(s, 1, ops, N);
    uint32_t x = 12345;
    for (int i = 0; i < N; i++) {
        x = x * 1664525u + 1013904223u;
        ops[i] = op_level(ids[i], (int32_t)(x >> 16));
    }
    ok(s, 1, ops, N);
    ws_window_id other = new_window(s, 2, R(50, 50, 5, 5));
    reset_damage(s);

    // Another client's single change rebuilds the shown order for all 4096 windows.
    scene_work = 0;
    ok1(s, 2, op_level(other, 7));
    unsigned long long work = scene_work;
    CHECK(work > 0);
    CHECK(work <= (unsigned long long)N * 64);

    // What the 4096 windows cover is no part of it, however they lie.
    for (int i = 0; i < N; i++)
        ops[i] = op_flags(ids[i], WS_WINDOW_OPAQUE);
    ok(s, 1, ops, N);
    for (int i = 0; i < N; i++)
        ops[i] = op_surface(ids[i], 1, 1, 1, R(0, 0, 0, 0));
    ok(s, 1, ops, N);
    for (int i = 0; i < N; i++)
        ops[i] = op_bounds(ids[i], i < 100   ? R(i * 2, 0, 1, 200)
                                   : i < 200 ? R(0, i * 2 - 200, 200, 1)
                                             : R(1, 1, 198, 198));
    ok(s, 1, ops, N);
    scene_work = 0;
    ok1(s, 2, op_level(other, 8));
    CHECK(scene_work <= work + work / 4);
    ok1(s, 2, op_level(other, 7));

    // Nor what they show: a commit that changes 200 surfaces beside them.
    ws_window_id few[200];
    struct ws_op many[200];
    for (int i = 0; i < 200; i++) {
        few[i] = new_window(s, 3, R(0, 0, 1, 1));
        many[i] = op_surface(few[i], (uint32_t)i + 1, 1, 1, R(0, 0, 0, 0));
    }
    scene_work = 0;
    ok(s, 3, many, 200);
    CHECK(scene_work <= work + 200 * 64);
    scene_work = 0;
    for (int i = 0; i < 200; i++)
        many[i] = op_order(few[i], i % 2 == 0 ? WS_PLACE_BELOW : WS_PLACE_ABOVE, few[199 - i]);
    ok(s, 3, many, 200);
    for (int i = 0; i < 200; i++)
        many[i] = op_destroy(few[i]);
    ok(s, 3, many, 200);
    CHECK(scene_work <= 2 * (work + 200 * 64));
    ws_scene_client_gone(s, 3);

    // The shown order is highest level first and keeps order among equal levels.
    static const struct ws_window *front[N + 1];
    size_t count = ws_scene_front_to_back(s, front, N + 1);
    CHECK(count == (size_t)N + 1);
    for (size_t i = 1; i < count; i++)
        CHECK(front[i - 1]->level >= front[i]->level);

    // A failed allocation during that rebuild leaves the scene as it was.
    struct ws_op one = op_level(other, 7);
    alloc_calls = 0;
    alloc_fail_at = ~0UL;
    ok1(s, 2, one);
    unsigned long total = alloc_calls;
    CHECK(total > 0);
    bool saw_failure = false;
    for (unsigned long k = 0; k < total; k++) {
        struct ws_scene snap = *s;
        size_t failed = 999;
        alloc_calls = 0;
        alloc_fail_at = k;
        enum ws_status st = ws_scene_apply(s, 2, &one, 1, &failed);
        alloc_fail_at = ~0UL;
        if (st == WS_ERR_NO_MEMORY) {
            saw_failure = true;
            CHECK(failed == 0);
            CHECK(same_scene(&snap, s));
        }
        else {
            CHECK(st == WS_OK);
        }
    }
    CHECK(saw_failure);
    ws_scene_destroy(s);
}

struct cost {
    size_t bytes;
    unsigned long long work;
};

static struct cost cost_of(struct ws_scene *s, ws_client_id client, struct ws_op op)
{
    alloc_bytes = 0;
    scene_work = 0;
    ok1(s, client, op);
    struct cost cost = {alloc_bytes, scene_work};
    reset_damage(s);
    return cost;
}

// What a program does in each frame costs it the same, whatever windows the others have.
static void test_cost_beside_others(void)
{
    enum { CLIENTS = 8, EACH = 1024, OPS = 7 };
    static struct ws_op ops[EACH * 2];
    struct cost alone[OPS], beside[OPS];
    for (int others = 0; others < 2; others++) {
        struct cost *cost = others ? beside : alone;
        struct ws_scene *s = make_scene(1, D2);
        for (ws_client_id c = 10; others && c < 10 + CLIENTS; c++) {
            for (int i = 0; i < EACH; i++) {
                ws_window_id id = 0;
                CHECK(ws_scene_window_create(s, c, &id) == WS_OK);
                ops[2 * i] = op_surface(id, (uint32_t)i + 1, 1, 1, R(0, 0, 0, 0));
                ops[2 * i + 1] = op_order(id, WS_PLACE_ABOVE, 0);
            }
            ok(s, c, ops, EACH * 2);
        }
        ws_window_id shown = new_window(s, 1, R(0, 0, 20, 20));
        ws_window_id hidden = new_window(s, 1, R(0, 0, 20, 20));
        ok1(s, 1, op_surface(shown, 1, 20, 20, R(0, 0, 0, 0)));
        ok1(s, 1, op_order(hidden, WS_PLACE_OUT, 0));
        reset_damage(s);
        cost[0] = cost_of(s, 1, op_surface(shown, 1, 20, 20, R(1, 1, 2, 2)));
        cost[1] = cost_of(s, 1, op_surface(shown, 2, 20, 20, R(1, 1, 2, 2)));
        cost[2] = cost_of(s, 1, op_bounds(shown, R(3, 3, 20, 20)));
        cost[3] = cost_of(s, 1, op_alpha(shown, 0.5f));
        cost[4] = cost_of(s, 1, op_flags(shown, WS_WINDOW_SHADOW));
        cost[5] = cost_of(s, 1, op_level(hidden, 3));
        cost[6] = cost_of(s, 1, op_destroy(hidden));
        ws_scene_destroy(s);
    }
    for (int i = 0; i < OPS; i++) {
        CHECK(beside[i].bytes <= alone[i].bytes);
        CHECK(beside[i].work <= alone[i].work + 64); // places looked at in the table of numbers
    }
}

// Nor does it cost more for windows that are long gone.
static void test_cost_after_many(void)
{
    struct ws_scene *s = make_scene(1, D2);
    ws_window_id shown = new_window(s, 1, R(0, 0, 20, 20));
    const struct cost before = cost_of(s, 1, op_bounds(shown, R(3, 3, 20, 20)));
    for (int i = 0; i < 20000; i++) {
        ws_window_id id = 0;
        CHECK(ws_scene_window_create(s, 2, &id) == WS_OK);
        ok1(s, 2, op_destroy(id));
        CHECK(s->slot_capacity <= 64);
    }
    const struct cost after = cost_of(s, 1, op_bounds(shown, R(4, 4, 20, 20)));
    CHECK(after.bytes <= before.bytes);
    CHECK(after.work <= before.work + 64);
    // The table that many windows needed goes when they have gone.
    static struct ws_op ops[4096];
    for (int i = 0; i < 4096; i++) {
        CHECK(ws_scene_window_create(s, 2, &ops[i].window) == WS_OK);
        ops[i].kind = WS_OP_DESTROY;
    }
    ok(s, 2, ops, 4096);
    for (int i = 0; i < 40000; i++) {
        ws_window_id id = 0;
        CHECK(ws_scene_window_create(s, 2, &id) == WS_OK);
        ok1(s, 2, op_destroy(id));
    }
    CHECK(s->slot_capacity <= 64);
    ws_scene_destroy(s);
}

// ---- what the book of the last server says (ADR-666) ----

static const uint8_t ROUND[WS_WIRE_TOKEN_SIZE] = {1, 2, 3};

#define N(count) ((ws_window_id)(1u << WS_EPOCH_SHIFT | (count))) // a window of the server before

static struct ws_book *book_of(const ws_window_id *places, size_t count)
{
    static struct ws_book memory;
    memset(&memory, 0xA5, sizeof memory);
    struct ws_book *book = ws_book_open(&memory, ROUND);
    const ws_window_id *none;
    CHECK(ws_book_read(book, &none) == 0);
    ws_book_write(book, places, count);
    return book;
}

static struct ws_scene *scene_after(struct ws_book *book)
{
    struct ws_scene *s = make_scene(2, D1);
    CHECK(ws_scene_keep_order(s, book) == WS_OK);
    return s;
}

static void book_says(const struct ws_book *book, const ws_window_id *places, size_t count)
{
    const ws_window_id *has;
    CHECK(ws_book_read(book, &has) == count);
    CHECK(count == 0 || memcmp(has, places, count * sizeof *places) == 0);
}

static void screen_says(const struct ws_scene *s, const ws_window_id *places, size_t count)
{
    const struct ws_window *shown[16];
    CHECK(ws_scene_front_to_back(s, shown, 16) == count);
    for (size_t i = 0; i < count; i++)
        CHECK(shown[i]->id == places[i]);
}

static void comes_back(struct ws_scene *s, ws_client_id client, const ws_window_id *back_to_front,
                       size_t count)
{
    struct ws_op ops[16];
    for (size_t i = 0; i < count; i++) {
        CHECK(ws_scene_window_restore(s, client, back_to_front[i]) == WS_OK);
        ops[i] = op_order(back_to_front[i], WS_PLACE_ABOVE, 0);
    }
    ok(s, client, ops, count);
}

#define LIST(...) (const ws_window_id[]){__VA_ARGS__}, sizeof((ws_window_id[]){__VA_ARGS__}) / 4

static void test_book(void)
{
    // Two servers, one after the other, and what the second leaves is what the first did.
    struct ws_book *book = book_of(LIST(N(1), N(2), N(3), N(4), N(5)));
    struct ws_scene *s = scene_after(book);
    CHECK(ws_scene_keep_order(s, book) == WS_ERR_INVALID);
    screen_says(s, NULL, 0);
    comes_back(s, 20, LIST(N(4), N(2)));
    screen_says(s, LIST(N(2), N(4)));
    book_says(book, LIST(N(1), N(2), N(3), N(4), N(5)));
    comes_back(s, 10, LIST(N(5), N(3), N(1)));
    screen_says(s, LIST(N(1), N(2), N(3), N(4), N(5)));
    book_says(book, LIST(N(1), N(2), N(3), N(4), N(5)));
    // From then on ABOVE 0 is the front.
    ok1(s, 10, op_order(N(5), WS_PLACE_ABOVE, 0));
    book_says(book, LIST(N(5), N(1), N(2), N(3), N(4)));
    ws_scene_client_gone(s, 20);
    book_says(book, LIST(N(5), N(1), N(3)));
    ok1(s, 10, op_destroy(N(1)));
    ok1(s, 10, op_order(N(3), WS_PLACE_OUT, 0));
    book_says(book, LIST(N(5)));
    ws_scene_destroy(s);
    book_says(book, LIST(N(5)));

    // What others do meanwhile goes around the places that wait.
    book = book_of(LIST(N(1), N(2), N(3), N(4)));
    s = scene_after(book);
    comes_back(s, 10, LIST(N(3)));
    const ws_window_id front = new_window(s, 30, R(0, 0, 5, 5));
    const ws_window_id beside = new_window(s, 30, R(0, 0, 5, 5));
    const ws_window_id back = new_window(s, 30, R(0, 0, 5, 5));
    ok1(s, 30, op_order(beside, WS_PLACE_BELOW, N(3)));
    ok1(s, 30, op_order(back, WS_PLACE_BELOW, 0));
    book_says(book, LIST(front, N(1), N(2), N(3), beside, N(4), back));
    comes_back(s, 20, LIST(N(4), N(2), N(1)));
    screen_says(s, LIST(front, N(1), N(2), N(3), beside, N(4), back));
    ws_scene_destroy(s);

    // The client's own order holds where the book has another, and only as far as it must.
    book = book_of(LIST(N(1), N(2), N(3), N(4), N(5)));
    s = scene_after(book);
    comes_back(s, 10, LIST(N(2), N(5), N(4), N(1)));
    screen_says(s, LIST(N(1), N(4), N(5), N(2)));
    book_says(book, LIST(N(1), N(4), N(5), N(2), N(3)));
    ws_scene_destroy(s);

    // So it does over two commits, and for a window without a place in the middle.
    book = book_of(LIST(N(1), N(2), N(3)));
    s = scene_after(book);
    comes_back(s, 10, LIST(N(3)));
    comes_back(s, 10, LIST(N(7)));
    comes_back(s, 10, LIST(N(1)));
    screen_says(s, LIST(N(1), N(7), N(3)));
    book_says(book, LIST(N(1), N(7), N(2), N(3)));
    ws_scene_destroy(s);

    // Restored ones lose their places by the first ORDER that is another, by DESTROY, and by
    // nothing else: also not when their client goes before it has ordered them.
    book = book_of(LIST(N(1), N(2), N(3), N(4), N(5), N(6)));
    s = scene_after(book);
    for (uint32_t i = 1; i <= 5; i++)
        CHECK(ws_scene_window_restore(s, 10, N(i)) == WS_OK);
    ok1(s, 10, op_level(N(5), 0));
    book_says(book, LIST(N(1), N(2), N(3), N(4), N(5), N(6)));
    ok1(s, 10, op_order(N(1), WS_PLACE_OUT, 0));
    ok1(s, 10, op_destroy(N(2)));
    ok1(s, 10, op_order(N(3), WS_PLACE_BELOW, 0));
    ok1(s, 10, op_order(N(4), WS_PLACE_ABOVE, 0));
    ok1(s, 10, op_order(N(4), WS_PLACE_OUT, 0));
    book_says(book, LIST(N(5), N(6), N(3)));
    ws_scene_client_gone(s, 10);
    book_says(book, LIST(N(5), N(6)));
    comes_back(s, 11, LIST(N(6), N(5)));
    screen_says(s, LIST(N(5), N(6)));
    ws_scene_destroy(s);

    // A window that another client has since is not one that the client has in place.
    book = book_of(LIST(N(1), N(2), N(3)));
    s = scene_after(book);
    comes_back(s, 10, LIST(N(1)));
    CHECK(ws_scene_window_restore(s, 10, N(3)) == WS_OK);
    ok1(s, 10, op_destroy(N(1)));
    comes_back(s, 20, LIST(N(1)));
    comes_back(s, 20, LIST(N(2)));
    ok1(s, 10, op_order(N(3), WS_PLACE_ABOVE, 0));
    screen_says(s, LIST(N(2), N(1), N(3)));
    ws_scene_destroy(s);

    // Levels hold over the book.
    book = book_of(LIST(N(1), N(2)));
    s = scene_after(book);
    CHECK(ws_scene_window_restore(s, 10, N(2)) == WS_OK);
    ok1(s, 10, op_level(N(2), 5));
    ok1(s, 10, op_order(N(2), WS_PLACE_ABOVE, 0));
    comes_back(s, 20, LIST(N(1)));
    screen_says(s, LIST(N(2), N(1)));
    ok1(s, 10, op_level(N(2), 0));
    screen_says(s, LIST(N(1), N(2)));
    ws_scene_destroy(s);
}

// A commit that fails, for a wrong op or for memory, leaves all as it was, the book too.
static void test_book_failures(void)
{
    for (unsigned long fail = 0; fail < 40; fail++) {
        struct ws_book *book = book_of(LIST(N(1), N(2), N(3), N(4)));
        struct ws_scene *s = make_scene(2, D1);
        size_t at = 0;
        enum ws_status status;
        alloc_fail_at = alloc_calls + fail;
        while ((status = ws_scene_keep_order(s, book)) == WS_ERR_NO_MEMORY)
            alloc_fail_at = ~0UL;
        CHECK(status == WS_OK);
        alloc_fail_at = ~0UL;
        comes_back(s, 20, LIST(N(3)));
        for (uint32_t i = 1; i <= 4; i += i == 2 ? 2 : 1)
            CHECK(ws_scene_window_restore(s, 10, N(i)) == WS_OK);
        struct ws_op ops[5] = {op_order(N(4), WS_PLACE_ABOVE, 0), op_order(N(2), WS_PLACE_ABOVE, 0),
                               op_order(N(1), WS_PLACE_ABOVE, 0), op_order(N(4), WS_PLACE_OUT, 0),
                               op_order(N(2), WS_PLACE_ABOVE, N(4))};
        CHECK(ws_scene_apply(s, 10, ops, 5, &at) == WS_ERR_INVALID && at == 4);
        alloc_fail_at = alloc_calls + fail;
        status = ws_scene_apply(s, 10, ops, 3, &at);
        alloc_fail_at = ~0UL;
        if (status != WS_OK) {
            CHECK(status == WS_ERR_NO_MEMORY);
            screen_says(s, LIST(N(3)));
            book_says(book, LIST(N(1), N(2), N(3), N(4)));
            ok(s, 10, ops, 3);
        }
        screen_says(s, LIST(N(1), N(2), N(3), N(4)));
        book_says(book, LIST(N(1), N(2), N(3), N(4)));
        ws_scene_destroy(s);
    }
}

static void test_book_contents(void)
{
    // What no server can have written is no order.
    static const ws_window_id bad[][3] = {
        {N(1), 0, N(2)}, {N(1), N(2), N(1)}, {N(1), 5, N(2)}, {N(1), 2u << 24 | 1, N(2)}};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        struct ws_book *book = book_of(bad[i], 3);
        struct ws_scene *s = scene_after(book);
        comes_back(s, 10, LIST(N(1)));
        comes_back(s, 20, LIST(N(2)));
        screen_says(s, LIST(N(2), N(1)));
        book_says(book, LIST(N(2), N(1)));
        ws_scene_destroy(s);
    }
    // Nor is one of another round, or a count that cannot be.
    struct ws_book *book = book_of(LIST(N(1), N(2)));
    uint8_t other[WS_WIRE_TOKEN_SIZE] = {9};
    CHECK(ws_book_open(book, ROUND) == book);
    book_says(book, LIST(N(1), N(2)));
    ws_book_open(book, other);
    book_says(book, NULL, 0);
    ws_book_open(book, ROUND);
    book_says(book, NULL, 0);
    atomic_store(&book->state, (uint64_t)(WS_BOOK_PLACES + 1) << 1);
    book_says(book, NULL, 0);
    // A server that dies while it writes leaves the order before: only the other bank changes.
    ws_book_write(book, LIST(N(1), N(2)));
    const uint64_t state = atomic_load(&book->state);
    ws_book_write(book, LIST(N(3)));
    atomic_store(&book->state, state);
    book_says(book, LIST(N(1), N(2)));
}

// Windows that never come back: their places are not kept without end, and the front ones longest.
static void test_book_limit(void)
{
    static ws_window_id places[WS_BOOK_PLACES];
    for (uint32_t i = 0; i < WS_BOOK_PLACES; i++)
        places[i] = N(i + 1);
    struct ws_book *book = book_of(places, WS_BOOK_PLACES);
    struct ws_scene *s = scene_after(book);
    comes_back(s, 10, LIST(places[WS_BOOK_PLACES - 2]));
    const ws_window_id a = new_window(s, 30, R(0, 0, 5, 5)), b = new_window(s, 30, R(0, 0, 5, 5));
    const ws_window_id *has;
    CHECK(ws_book_read(book, &has) == WS_BOOK_PLACES);
    CHECK(has[0] == b && has[1] == a && has[2] == places[0]);
    CHECK(has[WS_BOOK_PLACES - 1] == places[WS_BOOK_PLACES - 2]);
    CHECK(has[WS_BOOK_PLACES - 2] == places[WS_BOOK_PLACES - 4]);
    screen_says(s, LIST(b, a, places[WS_BOOK_PLACES - 2]));
    ws_scene_destroy(s);
}

int main(void)
{
    test_book();
    test_book_failures();
    test_book_contents();
    test_book_limit();
    test_cost_beside_others();
    test_cost_after_many();
    test_numbers_and_epochs();
    test_damage_bounded();
    test_offscreen_damage();
    test_visibility_drain_work();
    test_commit_work();
    test_restore();
    test_ordering_sequence();
    test_levels_and_order_rules();
    test_alpha_flags_and_shadow();
    test_sizes_and_positions();
    test_cover_and_visibility();
    test_cover_limit();
    test_client_gone();
    test_gone_between();
    test_surfaces_and_releases();
    test_surface_rules_and_damage();
    test_displays();
    test_commit_rules();
    test_alloc_failures();
    test_undo();
    printf("skylight_scene: %lu checks, 0 failed\n", checks);
    return 0;
}
#endif
