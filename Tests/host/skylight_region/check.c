// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host test for ws_region: set operations checked against a bitmap and a simple
// reference, limits, growth, failed allocation and a fuzzer.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ws_region.h"

static bool alloc_fail;
static unsigned long alloc_calls;

static void *test_realloc(void *ptr, size_t size);

// The allocation failure test replaces realloc while compiling ws_region.c here.
#define realloc test_realloc
#include "ws_region.c"
#undef realloc

static void *test_realloc(void *ptr, size_t size)
{
    alloc_calls++;
    if (alloc_fail)
        return NULL;
    return realloc(ptr, size);
}

#if !defined(REGION_FUZZ) && !defined(REGION_FUZZ_STANDALONE)
static unsigned long checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

#define GRID_W 32
#define GRID_H 20
#define GRID_X0 (-3)
#define GRID_Y0 (-2)

static uint64_t rng_state;

static uint32_t next_u32(void)
{
    rng_state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = rng_state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    z ^= z >> 31;
    return (uint32_t)(z >> 32);
}

static void bitmap_clear(bool bm[GRID_H][GRID_W])
{
    memset(bm, 0, sizeof(bool[GRID_H][GRID_W]));
}

static void bitmap_add(bool bm[GRID_H][GRID_W], struct ws_rect r)
{
    for (int32_t yy = r.y; yy < r.y + r.height; yy++)
        for (int32_t xx = r.x; xx < r.x + r.width; xx++)
            bm[yy - GRID_Y0][xx - GRID_X0] = true;
}

static void bitmap_sub(bool bm[GRID_H][GRID_W], struct ws_rect r)
{
    for (int32_t yy = r.y; yy < r.y + r.height; yy++)
        for (int32_t xx = r.x; xx < r.x + r.width; xx++)
            bm[yy - GRID_Y0][xx - GRID_X0] = false;
}

static void bitmap_intersect(bool bm[GRID_H][GRID_W], struct ws_rect r)
{
    for (int32_t gy = 0; gy < GRID_H; gy++)
        for (int32_t gx = 0; gx < GRID_W; gx++) {
            int32_t xx = gx + GRID_X0;
            int32_t yy = gy + GRID_Y0;
            bool inside = xx >= r.x && xx < r.x + r.width && yy >= r.y && yy < r.y + r.height;
            if (!inside)
                bm[gy][gx] = false;
        }
}

static bool bitmap_equal(const bool a[GRID_H][GRID_W], const bool b[GRID_H][GRID_W])
{
    bool equal = true;

    for (int32_t gy = 0; gy < GRID_H; gy++)
        for (int32_t gx = 0; gx < GRID_W; gx++)
            if (a[gy][gx] != b[gy][gx])
                equal = false;
    return equal;
}

static uint64_t bitmap_area(const bool bm[GRID_H][GRID_W])
{
    uint64_t area = 0;

    for (int32_t gy = 0; gy < GRID_H; gy++)
        for (int32_t gx = 0; gx < GRID_W; gx++)
            if (bm[gy][gx])
                area++;
    return area;
}

static struct ws_rect bitmap_bounds(const bool bm[GRID_H][GRID_W])
{
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
    bool any = false;

    for (int32_t gy = 0; gy < GRID_H; gy++)
        for (int32_t gx = 0; gx < GRID_W; gx++)
            if (bm[gy][gx]) {
                int32_t xx = gx + GRID_X0;
                int32_t yy = gy + GRID_Y0;
                if (!any || xx < left)
                    left = xx;
                if (!any || yy < top)
                    top = yy;
                if (!any || xx + 1 > right)
                    right = xx + 1;
                if (!any || yy + 1 > bottom)
                    bottom = yy + 1;
                any = true;
            }
    if (!any)
        return (struct ws_rect){0, 0, 0, 0};
    return (struct ws_rect){left, top, right - left, bottom - top};
}

static void region_check(const struct ws_region *r, const bool bm[GRID_H][GRID_W])
{
    bool seen[GRID_H][GRID_W];
    bool ok = true;
    bool contains_ok = true;
    struct ws_rect eb;
    struct ws_rect ab;

    memset(seen, 0, sizeof seen);
    for (size_t i = 0; i < r->count; i++) {
        struct ws_rect q = r->rects[i];
        if (ws_rect_empty(q)) {
            ok = false;
            continue;
        }
        if (q.x < GRID_X0 || q.y < GRID_Y0 || q.x + q.width > GRID_X0 + GRID_W ||
            q.y + q.height > GRID_Y0 + GRID_H) {
            ok = false;
            continue;
        }
        for (int32_t yy = q.y; yy < q.y + q.height; yy++)
            for (int32_t xx = q.x; xx < q.x + q.width; xx++) {
                if (seen[yy - GRID_Y0][xx - GRID_X0])
                    ok = false;
                seen[yy - GRID_Y0][xx - GRID_X0] = true;
            }
    }
    CHECK(ok);
    CHECK(bitmap_equal(seen, bm));
    CHECK(ws_region_area(r) == bitmap_area(bm));
    eb = bitmap_bounds(bm);
    ab = ws_region_bounds(r);
    CHECK(ab.x == eb.x && ab.y == eb.y && ab.width == eb.width && ab.height == eb.height);
    for (int32_t gy = 0; gy < GRID_H; gy++)
        for (int32_t gx = 0; gx < GRID_W; gx++) {
            int32_t xx = gx + GRID_X0;
            int32_t yy = gy + GRID_Y0;
            if (ws_region_contains(r, xx, yy) != bm[gy][gx])
                contains_ok = false;
        }
    if (ws_region_contains(r, GRID_X0 - 1, GRID_Y0) ||
        ws_region_contains(r, GRID_X0, GRID_Y0 - 1) ||
        ws_region_contains(r, GRID_X0 + GRID_W, GRID_Y0) ||
        ws_region_contains(r, GRID_X0, GRID_Y0 + GRID_H))
        contains_ok = false;
    CHECK(contains_ok);
}

static void test_empty_region(void)
{
    struct ws_region r = {0};
    struct ws_region other = {0};
    struct ws_rect b = ws_region_bounds(&r);

    CHECK(ws_region_area(&r) == 0);
    CHECK(b.x == 0 && b.y == 0 && b.width == 0 && b.height == 0);
    CHECK(!ws_region_contains(&r, 0, 0));
    CHECK(!ws_region_contains(&r, WS_COORD_MAX, -WS_COORD_MAX));
    CHECK(ws_region_subtract(&r, (struct ws_rect){1, 1, 2, 2}) == WS_OK);
    CHECK(r.count == 0);
    CHECK(ws_region_intersect(&r, (struct ws_rect){1, 1, 2, 2}) == WS_OK);
    CHECK(r.count == 0);
    ws_region_simplify(&r, 0);
    CHECK(r.count == 0);
    CHECK(ws_region_copy(&other, &r) == WS_OK);
    CHECK(other.count == 0 && ws_region_area(&other) == 0);
    ws_region_clear(&r);
    ws_region_free(&r);
    ws_region_free(&other);
}

static void test_empty_rects(void)
{
    struct ws_region r = {0};
    struct ws_region c = {0};
    bool bm[GRID_H][GRID_W];
    const struct ws_rect empties[] = {
        {0, 0, 0, 0},
        {5, 5, 0, 7},
        {5, 5, 7, 0},
        {-WS_COORD_MAX, WS_COORD_MAX, 0, WS_SIZE_MAX},
        {WS_COORD_MAX, -WS_COORD_MAX, WS_SIZE_MAX, 0},
    };
    size_t empties_n = sizeof empties / sizeof empties[0];

    bitmap_clear(bm);
    for (size_t i = 0; i < empties_n; i++) {
        CHECK(ws_rect_valid(empties[i]));
        CHECK(ws_rect_empty(empties[i]));
        CHECK(ws_region_add(&r, empties[i]) == WS_OK);
        CHECK(r.count == 0);
        CHECK(ws_region_subtract(&r, empties[i]) == WS_OK);
        CHECK(r.count == 0);
        CHECK(!ws_region_contains(&r, empties[i].x, empties[i].y));
    }
    region_check(&r, bm);
    CHECK(ws_region_add(&r, (struct ws_rect){4, 4, 5, 5}) == WS_OK);
    bitmap_add(bm, (struct ws_rect){4, 4, 5, 5});
    for (size_t i = 0; i < empties_n; i++) {
        CHECK(ws_region_add(&r, empties[i]) == WS_OK);
        region_check(&r, bm);
        CHECK(ws_region_subtract(&r, empties[i]) == WS_OK);
        region_check(&r, bm);
    }
    CHECK(ws_region_copy(&c, &r) == WS_OK);
    CHECK(ws_region_intersect(&c, (struct ws_rect){4, 4, 0, 1}) == WS_OK);
    CHECK(c.count == 0 && ws_region_area(&c) == 0);
    {
        struct ws_rect b = ws_region_bounds(&c);

        CHECK(b.x == 0 && b.y == 0 && b.width == 0 && b.height == 0);
    }
    ws_region_free(&r);
    ws_region_free(&c);
}

static void test_basic_ops(void)
{
    struct ws_region r = {0};
    bool bm[GRID_H][GRID_W];

    bitmap_clear(bm);
    region_check(&r, bm);
    CHECK(ws_region_add(&r, (struct ws_rect){2, 2, 6, 5}) == WS_OK);
    bitmap_add(bm, (struct ws_rect){2, 2, 6, 5});
    region_check(&r, bm);
    CHECK(ws_region_add(&r, (struct ws_rect){5, 4, 6, 6}) == WS_OK);
    bitmap_add(bm, (struct ws_rect){5, 4, 6, 6});
    region_check(&r, bm);
    CHECK(ws_region_contains(&r, 10, 9));
    CHECK(!ws_region_contains(&r, 11, 9));
    CHECK(ws_region_subtract(&r, (struct ws_rect){4, 3, 5, 4}) == WS_OK);
    bitmap_sub(bm, (struct ws_rect){4, 3, 5, 4});
    region_check(&r, bm);
    CHECK(ws_region_intersect(&r, (struct ws_rect){-3, 0, 15, 12}) == WS_OK);
    bitmap_intersect(bm, (struct ws_rect){-3, 0, 15, 12});
    region_check(&r, bm);
    CHECK(ws_region_subtract(&r, (struct ws_rect){GRID_X0, GRID_Y0, GRID_W, GRID_H}) == WS_OK);
    bitmap_clear(bm);
    region_check(&r, bm);
    CHECK(r.count == 0);

    // Adding a rectangle that covers everything leaves one rectangle.
    CHECK(ws_region_add(&r, (struct ws_rect){-2, -1, 8, 7}) == WS_OK);
    bitmap_add(bm, (struct ws_rect){-2, -1, 8, 7});
    CHECK(ws_region_add(&r, (struct ws_rect){-1, 0, 2, 2}) == WS_OK);
    bitmap_add(bm, (struct ws_rect){-1, 0, 2, 2});
    region_check(&r, bm);
    CHECK(ws_region_add(&r, (struct ws_rect){-3, -2, 12, 10}) == WS_OK);
    bitmap_add(bm, (struct ws_rect){-3, -2, 12, 10});
    region_check(&r, bm);
    CHECK(r.count == 1);

    // A subtract that cuts a corner gives two pieces; one inside gives four.
    CHECK(ws_region_intersect(&r, (struct ws_rect){0, 0, 6, 6}) == WS_OK);
    bitmap_intersect(bm, (struct ws_rect){0, 0, 6, 6});
    region_check(&r, bm);
    CHECK(ws_region_subtract(&r, (struct ws_rect){5, 5, 1, 1}) == WS_OK);
    bitmap_sub(bm, (struct ws_rect){5, 5, 1, 1});
    region_check(&r, bm);
    CHECK(ws_region_subtract(&r, (struct ws_rect){2, 2, 2, 2}) == WS_OK);
    bitmap_sub(bm, (struct ws_rect){2, 2, 2, 2});
    region_check(&r, bm);

    // Copy replaces the destination count, including stale rectangles.
    {
        struct ws_region d = {0};
        bool dbm[GRID_H][GRID_W];

        bitmap_clear(dbm);
        CHECK(ws_region_add(&d, (struct ws_rect){0, 0, 2, 2}) == WS_OK);
        CHECK(ws_region_add(&d, (struct ws_rect){4, 4, 2, 2}) == WS_OK);
        CHECK(ws_region_copy(&d, &r) == WS_OK);
        memcpy(dbm, bm, sizeof dbm);
        region_check(&d, dbm);
        CHECK(ws_region_copy(&d, &d) == WS_OK);
        region_check(&d, dbm);
        ws_region_free(&d);
    }

    // Simplify with more rectangles than most replaces them by the bounds.
    {
        struct ws_rect eb = bitmap_bounds(bm);

        ws_region_simplify(&r, 1);
        CHECK(r.count == 1);
        CHECK(r.rects[0].x == eb.x && r.rects[0].y == eb.y && r.rects[0].width == eb.width &&
              r.rects[0].height == eb.height);
        bitmap_clear(bm);
        bitmap_add(bm, eb);
        region_check(&r, bm);
    }

    // Simplify of a single rectangle with most 0 keeps its bounds, which equal it.
    {
        struct ws_region one = {0};
        bool obm[GRID_H][GRID_W];

        bitmap_clear(obm);
        CHECK(ws_region_add(&one, (struct ws_rect){0, 0, 3, 3}) == WS_OK);
        bitmap_add(obm, (struct ws_rect){0, 0, 3, 3});
        ws_region_simplify(&one, 0);
        region_check(&one, obm);
        ws_region_free(&one);
    }
    ws_region_free(&r);
}

static void test_limits(void)
{
    const int32_t coord_max = WS_COORD_MAX;
    const int32_t size_max = WS_SIZE_MAX;
    struct ws_region r = {0};
    struct ws_region r2 = {0};
    struct ws_rect hi = {coord_max, coord_max, size_max, size_max};
    struct ws_rect lo = {-coord_max, -coord_max, size_max, size_max};
    struct ws_rect b;
    struct ws_rect corner;
    uint64_t big;

    CHECK(ws_rect_valid(hi));
    CHECK(ws_rect_valid(lo));
    CHECK(ws_rect_valid((struct ws_rect){coord_max, -coord_max, 0, 0}));
    CHECK(!ws_rect_valid((struct ws_rect){coord_max + 1, 0, 1, 1}));
    CHECK(!ws_rect_valid((struct ws_rect){0, -coord_max - 1, 1, 1}));
    CHECK(!ws_rect_valid((struct ws_rect){0, 0, size_max + 1, 1}));
    CHECK(!ws_rect_valid((struct ws_rect){0, 0, 1, size_max + 1}));
    CHECK(!ws_rect_valid((struct ws_rect){0, 0, -1, 1}));

    CHECK(ws_region_add(&r, hi) == WS_OK);
    CHECK(r.count == 1);
    big = (uint64_t)size_max * (uint64_t)size_max;
    CHECK(ws_region_area(&r) == big);
    b = ws_region_bounds(&r);
    CHECK(b.x == hi.x && b.y == hi.y && b.width == hi.width && b.height == hi.height);
    CHECK(ws_region_contains(&r, coord_max, coord_max));
    CHECK(ws_region_contains(&r, coord_max + size_max - 1, coord_max + size_max - 1));
    CHECK(!ws_region_contains(&r, coord_max + size_max, coord_max));
    CHECK(!ws_region_contains(&r, coord_max - 1, coord_max));
    CHECK(!ws_region_contains(&r, coord_max, coord_max - 1));

    CHECK(ws_region_add(&r, lo) == WS_OK);
    CHECK(r.count == 2);
    CHECK(ws_region_area(&r) == 2 * big);
    b = ws_region_bounds(&r);
    CHECK(b.x == -coord_max && b.y == -coord_max);
    CHECK(b.width == 2 * coord_max + size_max);
    CHECK(b.height == 2 * coord_max + size_max);
    CHECK(!ws_rect_valid(b));
    CHECK(ws_region_contains(&r, -coord_max, -coord_max));
    CHECK(ws_region_contains(&r, -coord_max + size_max - 1, -coord_max + size_max - 1));
    CHECK(!ws_region_contains(&r, 0, 0));
    CHECK(!ws_region_contains(&r, coord_max - 1, coord_max - 1));

    // A one-cell cut at the far corner of the upper rectangle.
    corner = (struct ws_rect){coord_max + size_max - 1, coord_max + size_max - 1, 1, 1};
    CHECK(ws_region_subtract(&r, corner) == WS_OK);
    CHECK(ws_region_area(&r) == 2 * big - 1);
    CHECK(!ws_region_contains(&r, corner.x, corner.y));
    CHECK(ws_region_contains(&r, corner.x - 1, corner.y));

    // Simplifying to one rectangle gives bounds that need not be valid.
    ws_region_simplify(&r, 1);
    CHECK(r.count == 1);
    b = ws_region_bounds(&r);
    CHECK(b.x == -coord_max && b.y == -coord_max);
    CHECK(b.width == 2 * coord_max + size_max);
    CHECK(b.height == 2 * coord_max + size_max);
    CHECK(!ws_rect_valid(b));
    CHECK(ws_region_contains(&r, 0, 0));
    CHECK(ws_region_area(&r) == (uint64_t)b.width * (uint64_t)b.height);

    // Intersect with a disjoint extreme rectangle empties the region.
    CHECK(ws_region_copy(&r2, &r) == WS_OK);
    CHECK(ws_region_copy(&r, &r2) == WS_OK);
    CHECK(ws_region_add(&r, hi) == WS_OK);
    {
        struct ws_region far = {0};

        CHECK(ws_region_add(&far, lo) == WS_OK);
        CHECK(ws_region_intersect(&far, hi) == WS_OK);
        CHECK(far.count == 0 && ws_region_area(&far) == 0);
        b = ws_region_bounds(&far);
        CHECK(b.x == 0 && b.y == 0 && b.width == 0 && b.height == 0);
        CHECK(ws_region_add(&far, hi) == WS_OK);
        CHECK(ws_region_intersect(&far, (struct ws_rect){-coord_max, -coord_max, 1, 1}) ==
              WS_OK);
        CHECK(far.count == 0);
        ws_region_free(&far);
    }

    // Subtracting the top half of the upper rectangle leaves the lower half.
    {
        struct ws_region half = {0};
        struct ws_rect top = {coord_max, coord_max, size_max, size_max / 2};

        CHECK(ws_region_add(&half, hi) == WS_OK);
        CHECK(ws_region_subtract(&half, top) == WS_OK);
        CHECK(half.count == 1);
        CHECK(ws_region_area(&half) == (uint64_t)size_max * (uint64_t)(size_max - size_max / 2));
        CHECK(!ws_region_contains(&half, coord_max, coord_max));
        CHECK(ws_region_contains(&half, coord_max, coord_max + size_max / 2));
        ws_region_free(&half);
    }

    ws_region_free(&r);
    ws_region_free(&r2);
}

static void test_growth(void)
{
    struct ws_region r = {0};
    struct ws_region r2 = {0};
    struct ws_region dst = {0};
    bool bm[GRID_H][GRID_W];
    bool bm2[GRID_H][GRID_W];
    bool bm_src[GRID_H][GRID_W];

    bitmap_clear(bm);
    for (int32_t i = 0; i < 20; i++) {
        struct ws_rect cell = {3 * (i % 10), (i / 10) * 5 + 1, 1, 1};

        CHECK(ws_region_add(&r, cell) == WS_OK);
        bitmap_add(bm, cell);
        CHECK(r.count == (size_t)(i + 1));
        region_check(&r, bm);
    }
    CHECK(r.count > 8);
    CHECK(r.capacity >= r.count);

    bitmap_clear(bm2);
    CHECK(ws_region_add(&r2, (struct ws_rect){0, 0, 12, 12}) == WS_OK);
    bitmap_add(bm2, (struct ws_rect){0, 0, 12, 12});
    for (int32_t hy = 0; hy < 3; hy++)
        for (int32_t hx = 0; hx < 3; hx++) {
            struct ws_rect hole = {2 + 3 * hx, 2 + 3 * hy, 1, 1};

            CHECK(ws_region_subtract(&r2, hole) == WS_OK);
            bitmap_sub(bm2, hole);
            region_check(&r2, bm2);
        }
    CHECK(r2.count > 8);
    CHECK(r2.capacity >= r2.count);

    memcpy(bm_src, bm, sizeof bm_src);
    CHECK(ws_region_copy(&dst, &r) == WS_OK);
    CHECK(dst.count == r.count);
    CHECK(dst.rects != r.rects);
    region_check(&dst, bm);
    CHECK(ws_region_add(&dst, (struct ws_rect){1, 10, 1, 1}) == WS_OK);
    bitmap_add(bm, (struct ws_rect){1, 10, 1, 1});
    region_check(&dst, bm);
    region_check(&r, bm_src);

    CHECK(ws_region_copy(&dst, &r2) == WS_OK);
    region_check(&dst, bm2);
    CHECK(ws_region_copy(&dst, &dst) == WS_OK);
    region_check(&dst, bm2);

    ws_region_free(&r);
    ws_region_free(&r2);
    ws_region_free(&dst);
}

static void test_free_reuse(void)
{
    struct ws_region r = {0};
    struct ws_region other = {0};
    bool bm[GRID_H][GRID_W];

    bitmap_clear(bm);
    CHECK(ws_region_add(&r, (struct ws_rect){1, 1, 5, 5}) == WS_OK);
    CHECK(ws_region_add(&r, (struct ws_rect){8, 2, 4, 4}) == WS_OK);
    ws_region_free(&r);
    CHECK(r.count == 0);
    CHECK(ws_region_area(&r) == 0);
    {
        struct ws_rect b = ws_region_bounds(&r);

        CHECK(b.x == 0 && b.y == 0 && b.width == 0 && b.height == 0);
    }
    CHECK(!ws_region_contains(&r, 1, 1));
    CHECK(ws_region_add(&r, (struct ws_rect){3, 3, 6, 4}) == WS_OK);
    bitmap_add(bm, (struct ws_rect){3, 3, 6, 4});
    region_check(&r, bm);

    ws_region_clear(&r);
    bitmap_clear(bm);
    region_check(&r, bm);
    CHECK(ws_region_add(&r, (struct ws_rect){-2, -1, 4, 3}) == WS_OK);
    bitmap_add(bm, (struct ws_rect){-2, -1, 4, 3});
    region_check(&r, bm);

    ws_region_free(&r);
    ws_region_free(&r);
    CHECK(r.count == 0);
    bitmap_clear(bm);
    region_check(&r, bm);
    CHECK(ws_region_add(&r, (struct ws_rect){2, 2, 3, 3}) == WS_OK);
    bitmap_add(bm, (struct ws_rect){2, 2, 3, 3});
    region_check(&r, bm);

    CHECK(ws_region_copy(&other, &r) == WS_OK);
    ws_region_free(&r);
    CHECK(ws_region_add(&r, (struct ws_rect){10, 10, 2, 2}) == WS_OK);
    region_check(&other, bm);
    ws_region_free(&r);
    ws_region_free(&other);
}

static struct ws_rect random_rect(void)
{
    uint32_t rx = next_u32();
    uint32_t ry = next_u32();
    uint32_t rw = next_u32();
    uint32_t rh = next_u32();
    int32_t x = GRID_X0 + (int32_t)(rx % (uint32_t)(GRID_W + 1));
    int32_t y = GRID_Y0 + (int32_t)(ry % (uint32_t)(GRID_H + 1));
    int32_t w = (int32_t)(rw % (uint32_t)(GRID_X0 + GRID_W - x + 1));
    int32_t h = (int32_t)(rh % (uint32_t)(GRID_Y0 + GRID_H - y + 1));

    return (struct ws_rect){x, y, w, h};
}

static void simplify_checked(struct ws_region *r, bool bm[GRID_H][GRID_W])
{
    struct ws_rect snap[GRID_W * GRID_H];
    size_t before = r->count;
    size_t most = (size_t)(next_u32() % 7u);
    bool same = true;

    CHECK(before <= (size_t)(GRID_W * GRID_H));
    if (before > 0)
        memcpy(snap, r->rects, before * sizeof(*r->rects));
    ws_region_simplify(r, most);
    if (before > most) {
        struct ws_rect eb = bitmap_bounds(bm);

        CHECK(r->count == 1);
        CHECK(r->rects[0].x == eb.x && r->rects[0].y == eb.y &&
              r->rects[0].width == eb.width && r->rects[0].height == eb.height);
        bitmap_clear(bm);
        bitmap_add(bm, eb);
    }
    else {
        CHECK(r->count == before);
        if (before > 0 && memcmp(r->rects, snap, before * sizeof(*r->rects)) != 0)
            same = false;
        CHECK(same);
    }
}

static void test_random_sequences(void)
{
    rng_state = 0x243F6A8885A308D3ULL;
    for (int seq = 0; seq < 8; seq++) {
        struct ws_region a = {0};
        struct ws_region b = {0};
        bool ma[GRID_H][GRID_W];
        bool mb[GRID_H][GRID_W];

        bitmap_clear(ma);
        bitmap_clear(mb);
        for (int step = 0; step < 250; step++) {
            unsigned int op = next_u32() % 9u;
            struct ws_rect rect = random_rect();

            if (op == 0) {
                CHECK(ws_region_add(&a, rect) == WS_OK);
                bitmap_add(ma, rect);
            }
            else if (op == 1) {
                CHECK(ws_region_subtract(&a, rect) == WS_OK);
                bitmap_sub(ma, rect);
            }
            else if (op == 2) {
                CHECK(ws_region_intersect(&a, rect) == WS_OK);
                bitmap_intersect(ma, rect);
            }
            else if (op == 3) {
                CHECK(ws_region_add(&b, rect) == WS_OK);
                bitmap_add(mb, rect);
            }
            else if (op == 4) {
                CHECK(ws_region_subtract(&b, rect) == WS_OK);
                bitmap_sub(mb, rect);
            }
            else if (op == 5) {
                CHECK(ws_region_intersect(&b, rect) == WS_OK);
                bitmap_intersect(mb, rect);
            }
            else if (op == 6) {
                CHECK(ws_region_copy(&a, &b) == WS_OK);
                memcpy(ma, mb, sizeof ma);
            }
            else if (op == 7) {
                CHECK(ws_region_copy(&b, &a) == WS_OK);
                memcpy(mb, ma, sizeof mb);
            }
            else {
                if ((next_u32() & 1u) == 0)
                    simplify_checked(&a, ma);
                else
                    simplify_checked(&b, mb);
            }
            region_check(&a, ma);
            region_check(&b, mb);
        }
        ws_region_free(&a);
        ws_region_free(&b);
    }
}

#define MAX_SNAP 64

struct snapshot {
    struct ws_rect *rects;
    size_t count;
    size_t capacity;
    struct ws_rect saved[MAX_SNAP];
};

static void snap_take(struct snapshot *s, const struct ws_region *r)
{
    s->rects = r->rects;
    s->count = r->count;
    s->capacity = r->capacity;
    CHECK(r->count <= MAX_SNAP);
    if (r->count > 0)
        memcpy(s->saved, r->rects, r->count * sizeof(*r->rects));
}

static void snap_same(const struct snapshot *s, const struct ws_region *r)
{
    bool same = true;

    CHECK(r->rects == s->rects);
    CHECK(r->count == s->count);
    CHECK(r->capacity == s->capacity);
    if (r->count != s->count || r->capacity != s->capacity)
        same = false;
    else if (r->count > 0 && memcmp(r->rects, s->saved, r->count * sizeof(*r->rects)) != 0)
        same = false;
    CHECK(same);
}

static void test_alloc_failure(void)
{
    struct ws_region r = {0};
    struct snapshot s;

    alloc_fail = true;
    alloc_calls = 0;
    snap_take(&s, &r);
    CHECK(ws_region_add(&r, (struct ws_rect){2, 2, 4, 4}) == WS_ERR_NO_MEMORY);
    CHECK(alloc_calls == 1);
    snap_same(&s, &r);
    alloc_fail = false;

    CHECK(ws_region_add(&r, (struct ws_rect){2, 2, 4, 4}) == WS_OK);
    CHECK(ws_region_area(&r) == 16);

    // A rectangle already covered splits nothing and allocates nothing; the
    // count stays one instead of the five a subtract-then-add would make.
    CHECK(ws_region_add(&r, (struct ws_rect){3, 3, 2, 2}) == WS_OK);
    CHECK(r.count == 1);
    CHECK(ws_region_area(&r) == 16);
    alloc_fail = true;
    alloc_calls = 0;
    snap_take(&s, &r);
    CHECK(ws_region_add(&r, (struct ws_rect){2, 2, 1, 1}) == WS_OK);
    CHECK(alloc_calls == 0);
    snap_same(&s, &r);
    alloc_fail = false;

    // A real split that grows: eight 4x4 squares spaced apart fill the first
    // capacity, and a 4x2 cutter into one of them makes three pieces and itself.
    {
        struct ws_region split = {0};

        for (int32_t i = 0; i < 8; i++)
            CHECK(ws_region_add(&split, (struct ws_rect){i * 6, 20, 4, 4}) == WS_OK);
        CHECK(split.count == 8);
        alloc_fail = true;
        alloc_calls = 0;
        snap_take(&s, &split);
        CHECK(ws_region_add(&split, (struct ws_rect){17, 21, 4, 2}) == WS_ERR_NO_MEMORY);
        CHECK(alloc_calls == 1);
        snap_same(&s, &split);
        alloc_fail = false;
        CHECK(ws_region_add(&split, (struct ws_rect){17, 21, 4, 2}) == WS_OK);
        CHECK(split.count == 11);
        CHECK(ws_region_area(&split) == 130);
        ws_region_free(&split);
    }

    // Intersect never allocates, even when realloc is armed to fail.
    {
        struct ws_region copy = {0};

        CHECK(ws_region_copy(&copy, &r) == WS_OK);
        alloc_fail = true;
        alloc_calls = 0;
        CHECK(ws_region_intersect(&copy, (struct ws_rect){2, 2, 4, 4}) == WS_OK);
        CHECK(alloc_calls == 0);
        alloc_fail = false;
        CHECK(ws_region_area(&copy) == 16);
        ws_region_free(&copy);
    }

    // Subtract that needs no growth runs even with realloc armed to fail.
    {
        struct ws_region sub = {0};

        CHECK(ws_region_add(&sub, (struct ws_rect){0, 0, 6, 6}) == WS_OK);
        alloc_fail = true;
        alloc_calls = 0;
        CHECK(ws_region_subtract(&sub, (struct ws_rect){3, 3, 2, 2}) == WS_OK);
        CHECK(alloc_calls == 0);
        CHECK(sub.count == 4);
        alloc_fail = false;
        CHECK(ws_region_area(&sub) == 32);

        // The next subtract splits four rectangles and must grow.
        alloc_fail = true;
        alloc_calls = 0;
        snap_take(&s, &sub);
        CHECK(ws_region_subtract(&sub, (struct ws_rect){1, 1, 1, 1}) == WS_ERR_NO_MEMORY);
        CHECK(alloc_calls == 1);
        snap_same(&s, &sub);
        alloc_fail = false;
        CHECK(ws_region_subtract(&sub, (struct ws_rect){1, 1, 1, 1}) == WS_OK);
        CHECK(ws_region_area(&sub) == 31);
        CHECK(sub.count > 4);
        ws_region_free(&sub);
    }

    // Copy failure leaves the destination alone; copy self never allocates.
    {
        struct ws_region src = {0};
        struct ws_region dst = {0};
        struct snapshot ds;

        for (int32_t i = 0; i < 9; i++)
            CHECK(ws_region_add(&src, (struct ws_rect){20 + i * 2, 10, 1, 1}) == WS_OK);
        CHECK(src.count == 9);
        CHECK(src.capacity >= 9);
        CHECK(ws_region_add(&dst, (struct ws_rect){0, 0, 3, 3}) == WS_OK);
        CHECK(ws_region_add(&dst, (struct ws_rect){5, 0, 3, 3}) == WS_OK);
        CHECK(dst.capacity == 8);

        alloc_fail = true;
        alloc_calls = 0;
        snap_take(&ds, &dst);
        CHECK(ws_region_copy(&dst, &src) == WS_ERR_NO_MEMORY);
        CHECK(alloc_calls == 1);
        snap_same(&ds, &dst);
        snap_take(&ds, &src);
        CHECK(ws_region_copy(&src, &src) == WS_OK);
        CHECK(alloc_calls == 1);
        snap_same(&ds, &src);
        alloc_fail = false;

        CHECK(ws_region_copy(&dst, &src) == WS_OK);
        CHECK(dst.count == src.count);
        CHECK(dst.rects != src.rects);
        CHECK(ws_region_area(&dst) == 9);
        CHECK(ws_region_add(&dst, (struct ws_rect){0, 0, 1, 1}) == WS_OK);
        CHECK(ws_region_area(&dst) == 10);
        CHECK(ws_region_area(&src) == 9);
        ws_region_free(&src);
        ws_region_free(&dst);
    }

    // Copy into a fresh destination failing leaves it empty and usable.
    {
        struct ws_region src = {0};
        struct ws_region dst = {0};

        CHECK(ws_region_add(&src, (struct ws_rect){1, 1, 3, 3}) == WS_OK);
        alloc_fail = true;
        alloc_calls = 0;
        snap_take(&s, &dst);
        CHECK(ws_region_copy(&dst, &src) == WS_ERR_NO_MEMORY);
        CHECK(alloc_calls == 1);
        snap_same(&s, &dst);
        alloc_fail = false;
        CHECK(ws_region_copy(&dst, &src) == WS_OK);
        CHECK(ws_region_area(&dst) == 9);
        ws_region_free(&src);
        ws_region_free(&dst);
    }

    ws_region_free(&r);
}

static void test_add_contained(void)
{
    struct ws_region r = {0};

    // Redundant adds of covered rectangles keep the region as it was, one
    // rectangle and no growth, however many times they are repeated.
    CHECK(ws_region_add(&r, (struct ws_rect){10, 10, 40, 40}) == WS_OK);
    CHECK(r.count == 1);
    for (int i = 0; i < 28; i++) {
        CHECK(ws_region_add(&r, (struct ws_rect){12 + i, 11 + i, 4, 3}) == WS_OK);
        CHECK(r.count == 1);
        CHECK(ws_region_area(&r) == 1600);
    }
    CHECK(ws_region_add(&r, (struct ws_rect){10, 10, 40, 40}) == WS_OK);
    CHECK(r.count == 1);
    ws_region_free(&r);

    // Covered by two rectangles together: no split and no growth either.
    CHECK(ws_region_add(&r, (struct ws_rect){0, 0, 8, 8}) == WS_OK);
    CHECK(ws_region_add(&r, (struct ws_rect){8, 0, 8, 8}) == WS_OK);
    CHECK(r.count == 2);
    CHECK(ws_region_add(&r, (struct ws_rect){0, 0, 16, 8}) == WS_OK);
    CHECK(r.count == 2);
    CHECK(ws_region_area(&r) == 128);
    CHECK(ws_region_add(&r, (struct ws_rect){4, 2, 8, 2}) == WS_OK);
    CHECK(r.count == 2);
    ws_region_free(&r);

    // Partly new still splits: the covered part is removed, the new part kept.
    CHECK(ws_region_add(&r, (struct ws_rect){0, 0, 10, 10}) == WS_OK);
    CHECK(ws_region_add(&r, (struct ws_rect){5, 5, 10, 10}) == WS_OK);
    CHECK(r.count == 3);
    CHECK(ws_region_area(&r) == 175);
    CHECK(ws_region_contains(&r, 14, 14));
    CHECK(ws_region_contains(&r, 4, 4));
    ws_region_free(&r);
}

#endif

#if defined(REGION_FUZZ) || defined(REGION_FUZZ_STANDALONE)
static void fuzz_require(bool cond, int line)
{
    if (!cond) {
        fprintf(stderr, "skylight_region fuzz invariant failed at line %d\n", line);
        abort();
    }
}

#define FZ_REQUIRE(cond) fuzz_require((cond), __LINE__)

static void fuzz_invariants(const struct ws_region *r)
{
    struct ws_rect b = ws_region_bounds(r);
    int64_t right = (int64_t)b.x + b.width;
    int64_t bottom = (int64_t)b.y + b.height;

    for (size_t i = 0; i < r->count; i++) {
        struct ws_rect q = r->rects[i];

        FZ_REQUIRE(!ws_rect_empty(q));
        FZ_REQUIRE((int64_t)q.x >= b.x && (int64_t)q.y >= b.y);
        FZ_REQUIRE((int64_t)q.x + q.width <= right);
        FZ_REQUIRE((int64_t)q.y + q.height <= bottom);
        FZ_REQUIRE(ws_region_contains(r, q.x, q.y));
        for (size_t j = i + 1; j < r->count; j++)
            FZ_REQUIRE(ws_rect_empty(ws_rect_intersect(q, r->rects[j])));
    }
    if (r->count == 0) {
        FZ_REQUIRE(b.x == 0 && b.y == 0 && b.width == 0 && b.height == 0);
        FZ_REQUIRE(ws_region_area(r) == 0);
    }
    else {
        int64_t left = r->rects[0].x;
        int64_t top = r->rects[0].y;
        int64_t far_right = (int64_t)r->rects[0].x + r->rects[0].width;
        int64_t far_bottom = (int64_t)r->rects[0].y + r->rects[0].height;

        for (size_t i = 1; i < r->count; i++) {
            struct ws_rect q = r->rects[i];

            if (q.x < left)
                left = q.x;
            if (q.y < top)
                top = q.y;
            if ((int64_t)q.x + q.width > far_right)
                far_right = (int64_t)q.x + q.width;
            if ((int64_t)q.y + q.height > far_bottom)
                far_bottom = (int64_t)q.y + q.height;
        }
        FZ_REQUIRE(ws_region_area(r) <= (uint64_t)b.width * (uint64_t)b.height);
        FZ_REQUIRE((int64_t)b.x == left && (int64_t)b.y == top);
        FZ_REQUIRE((int64_t)b.x + b.width == far_right);
        FZ_REQUIRE((int64_t)b.y + b.height == far_bottom);
    }
}

static struct ws_rect fuzz_rect(const uint8_t *p)
{
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;

    if ((p[0] & 1u) == 0) {
        x = (int32_t)(p[1] % 25u);
        y = (int32_t)(p[2] % 25u);
        w = (int32_t)(p[3] % (uint32_t)(25 - x));
        h = (int32_t)(p[4] % (uint32_t)(25 - y));
        return (struct ws_rect){x, y, w, h};
    }
    x = WS_COORD_MAX - (int32_t)(p[1] % 64u);
    y = -WS_COORD_MAX + (int32_t)(p[2] % 64u);
    w = (p[3] & 1u) ? WS_SIZE_MAX : (int32_t)(p[3] % 32u);
    h = (p[4] & 1u) ? WS_SIZE_MAX : (int32_t)(p[4] % 32u);
    if ((p[5] & 1u) != 0) {
        x = -x;
        y = -y;
    }
    return (struct ws_rect){x, y, w, h};
}

static void fuzz_run(const uint8_t *data, size_t size)
{
    struct ws_region a = {0};
    struct ws_region b = {0};
    size_t pos = 0;
    unsigned int step = 0;

    while (step < 12 && size - pos >= 8) {
        const uint8_t *p = data + pos;
        struct ws_rect rect = fuzz_rect(p + 1);
        unsigned int op = p[0] % 10u;
        bool arm = (p[6] & 0x10u) != 0;

        pos += 8;
        step++;
        FZ_REQUIRE(ws_rect_valid(rect));
        if (a.count > 16)
            ws_region_clear(&a);
        if (b.count > 16)
            ws_region_clear(&b);

        if (op == 0 || op == 3) {
            struct ws_region *t = op == 0 ? &a : &b;
            size_t old_count = t->count;
            size_t old_cap = t->capacity;
            struct ws_rect *old_ptr = t->rects;
            enum ws_status st;

            alloc_fail = arm;
            st = ws_region_add(t, rect);
            alloc_fail = false;
            FZ_REQUIRE(st == WS_OK || st == WS_ERR_NO_MEMORY);
            if (st == WS_ERR_NO_MEMORY)
                FZ_REQUIRE(t->count == old_count && t->capacity == old_cap &&
                           t->rects == old_ptr);
            else if (!ws_rect_empty(rect))
                FZ_REQUIRE(ws_region_contains(t, rect.x, rect.y));
        }
        else if (op == 1 || op == 4) {
            struct ws_region *t = op == 1 ? &a : &b;
            size_t old_count = t->count;
            size_t old_cap = t->capacity;
            struct ws_rect *old_ptr = t->rects;
            enum ws_status st;

            alloc_fail = arm;
            st = ws_region_subtract(t, rect);
            alloc_fail = false;
            FZ_REQUIRE(st == WS_OK || st == WS_ERR_NO_MEMORY);
            if (st == WS_ERR_NO_MEMORY)
                FZ_REQUIRE(t->count == old_count && t->capacity == old_cap &&
                           t->rects == old_ptr);
            else if (!ws_rect_empty(rect))
                FZ_REQUIRE(!ws_region_contains(t, rect.x, rect.y));
        }
        else if (op == 2 || op == 5) {
            struct ws_region *t = op == 2 ? &a : &b;
            enum ws_status st = ws_region_intersect(t, rect);

            FZ_REQUIRE(st == WS_OK);
            if (ws_rect_empty(rect))
                FZ_REQUIRE(t->count == 0);
            else
                for (size_t i = 0; i < t->count; i++) {
                    struct ws_rect q = t->rects[i];

                    FZ_REQUIRE(q.x >= rect.x && q.y >= rect.y);
                    FZ_REQUIRE((int64_t)q.x + q.width <= (int64_t)rect.x + rect.width);
                    FZ_REQUIRE((int64_t)q.y + q.height <= (int64_t)rect.y + rect.height);
                }
        }
        else if (op == 6 || op == 7) {
            struct ws_region *to = op == 6 ? &a : &b;
            struct ws_region *from = op == 6 ? &b : &a;
            size_t old_count = to->count;
            size_t old_cap = to->capacity;
            struct ws_rect *old_ptr = to->rects;
            enum ws_status st;

            alloc_fail = arm;
            st = ws_region_copy(to, from);
            alloc_fail = false;
            FZ_REQUIRE(st == WS_OK || st == WS_ERR_NO_MEMORY);
            if (st == WS_ERR_NO_MEMORY)
                FZ_REQUIRE(to->count == old_count && to->capacity == old_cap &&
                           to->rects == old_ptr);
            else {
                FZ_REQUIRE(to->count == from->count);
                if (to->count > 0)
                    FZ_REQUIRE(memcmp(to->rects, from->rects,
                                      to->count * sizeof(*to->rects)) == 0);
            }
        }
        else if (op == 8) {
            struct ws_region *t = (p[7] & 1u) != 0 ? &b : &a;
            struct ws_rect before = ws_region_bounds(t);
            size_t before_count = t->count;
            size_t most = (size_t)(p[5] % 8u);
            struct ws_rect after;

            ws_region_simplify(t, most);
            after = ws_region_bounds(t);
            if (before_count <= most)
                FZ_REQUIRE(t->count == before_count);
            else
                FZ_REQUIRE(t->count == 1 || before_count == 1);
            FZ_REQUIRE(after.x == before.x && after.y == before.y &&
                       after.width == before.width && after.height == before.height);
        }
        else {
            ws_region_free(&a);
            FZ_REQUIRE(a.rects == NULL);
            FZ_REQUIRE(a.count == 0 && a.capacity == 0);
        }
        fuzz_invariants(&a);
        fuzz_invariants(&b);
    }
    alloc_fail = false;
    ws_region_free(&a);
    ws_region_free(&b);
}
#endif

#ifdef REGION_FUZZ
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fuzz_run(data, size);
    return 0;
}
#endif

#ifdef REGION_FUZZ_STANDALONE
int main(void)
{
    uint64_t state = 0x123456789ABCDEF0ULL;
    uint8_t buf[64];

    for (unsigned long it = 0; it < 4000000UL; it++) {
        for (size_t i = 0; i < sizeof buf; i++) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            buf[i] = (uint8_t)(state >> 24);
        }
        fuzz_run(buf, sizeof buf);
    }
    printf("skylight_region: standalone fuzzer done\n");
    return 0;
}
#endif

#ifndef REGION_FUZZ
#ifndef REGION_FUZZ_STANDALONE
int main(void)
{
    test_empty_region();
    test_empty_rects();
    test_basic_ops();
    test_limits();
    test_growth();
    test_free_reuse();
    test_random_sequences();
    test_alloc_failure();
    test_add_contained();
    printf("skylight_region: %lu checks, 0 failed\n", checks);
    return 0;
}
#endif
#endif
