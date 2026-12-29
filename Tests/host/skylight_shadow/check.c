/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for window shadows: tile layout, the look's rules, bounds limits,
 * allocation failure, and composing a shadow with the software compositor.
 */
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ws_shadow.h"

static uint32_t image_pixel(const struct ws_image *image, uint32_t x, uint32_t y)
{
    const unsigned char *row =
        (const unsigned char *)image->pixels + (size_t)y * image->row_bytes;
    uint32_t value;

    memcpy(&value, row + (size_t)x * sizeof(value), sizeof(value));
    return value;
}

#if !defined(WS_SHADOW_FUZZ_LIB) && !defined(WS_SHADOW_FUZZ_STANDALONE)

static unsigned image_alpha(const struct ws_image *image, uint32_t x, uint32_t y)
{
    return (image_pixel(image, x, y) >> 24) & 0xffu;
}

static unsigned long checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

// ws_shadow.c is compiled with malloc renamed to this, so a test can make the one
// allocation fail and see the shadow left ready for ws_shadow_free.
static int shadow_fail_alloc;
static unsigned shadow_alloc_calls;

void *shadow_test_malloc(size_t size);
void *shadow_test_malloc(size_t size)
{
    shadow_alloc_calls++;
    if (shadow_fail_alloc)
        return NULL;
    return malloc(size);
}

static bool rect_equal(struct ws_rect a, struct ws_rect b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

static unsigned absdiff(unsigned a, unsigned b)
{
    return a > b ? a - b : b - a;
}

enum role {
    ROLE_TL,
    ROLE_TR,
    ROLE_BL,
    ROLE_BR,
    ROLE_TOP,
    ROLE_BOTTOM,
    ROLE_LEFT,
    ROLE_RIGHT,
    ROLE_COUNT
};

static void check_colours(const struct ws_image *image)
{
    for (uint32_t y = 0; y < image->height; y++) {
        for (uint32_t x = 0; x < image->width; x++) {
            uint32_t p = image_pixel(image, x, y);
            unsigned a = (p >> 24) & 0xffu;
            unsigned r = (p >> 16) & 0xffu;
            unsigned g = (p >> 8) & 0xffu;
            unsigned b = p & 0xffu;

            CHECK(r == 0 && g == 0 && b == 0);
            CHECK(r <= a && g <= a && b <= a);
        }
    }
}

static unsigned edge_alpha(const struct ws_image *image, bool horizontal_side, uint32_t i)
{
    return horizontal_side ? image_alpha(image, 0, i) : image_alpha(image, i, 0);
}

static void check_edge_monotone(const struct ws_image *image, bool horizontal_side,
                                bool inner_first)
{
    uint32_t length = horizontal_side ? image->height : image->width;

    for (uint32_t i = 1; i < length; i++) {
        if (inner_first)
            CHECK(edge_alpha(image, horizontal_side, i) <=
                  edge_alpha(image, horizontal_side, i - 1));
        else
            CHECK(edge_alpha(image, horizontal_side, i - 1) <=
                  edge_alpha(image, horizontal_side, i));
    }
    CHECK(edge_alpha(image, horizontal_side, inner_first ? 0 : length - 1) > 0);
    CHECK(edge_alpha(image, horizontal_side, inner_first ? length - 1 : 0) == 0);
}

static void check_corner_monotone(const struct ws_image *image, bool inner_left, bool inner_top)
{
    uint32_t w = image->width;
    uint32_t h = image->height;

    for (uint32_t y = 0; y < h; y++) {
        if (inner_left) {
            for (uint32_t x = 0; x + 1 < w; x++)
                CHECK(image_alpha(image, x + 1, y) <= image_alpha(image, x, y));
        } else {
            for (uint32_t x = 1; x < w; x++)
                CHECK(image_alpha(image, x - 1, y) <= image_alpha(image, x, y));
        }
    }
    for (uint32_t x = 0; x < w; x++) {
        if (inner_top) {
            for (uint32_t y = 0; y + 1 < h; y++)
                CHECK(image_alpha(image, x, y + 1) <= image_alpha(image, x, y));
        } else {
            for (uint32_t y = 1; y < h; y++)
                CHECK(image_alpha(image, x, y - 1) <= image_alpha(image, x, y));
        }
    }
    CHECK(image_alpha(image, inner_left ? 0 : w - 1, inner_top ? 0 : h - 1) > 0);
    CHECK(image_alpha(image, inner_left ? w - 1 : 0, inner_top ? h - 1 : 0) == 0);
}

static void check_scale(uint32_t scale)
{
    struct ws_shadow shadow;
    struct ws_layer layers[WS_SHADOW_LAYERS];
    const struct ws_layer *role[ROLE_COUNT] = {NULL};
    struct ws_rect window = {100, 120, 200, 150};
    int32_t m = WS_SHADOW_MARGIN;
    uint32_t margin_px = (uint32_t)WS_SHADOW_MARGIN * scale;
    float alpha = 0.75f;
    uint32_t squares = 0;
    uint32_t edges = 0;

    CHECK(ws_shadow_init(&shadow, scale) == WS_OK);
    CHECK(shadow.scale == scale);
    CHECK(shadow.memory != NULL);

    for (size_t i = 0; i < WS_SHADOW_LAYERS; i++) {
        const struct ws_image *im = &shadow.tiles[i];

        CHECK(im->pixels != NULL);
        CHECK(im->width > 0 && im->height > 0);
        CHECK(im->row_bytes >= (size_t)im->width * sizeof(uint32_t));
        CHECK(im->row_bytes % sizeof(uint32_t) == 0);
        CHECK((uintptr_t)im->pixels % sizeof(uint32_t) == 0);
        if (im->width == margin_px && im->height == margin_px)
            squares++;
        else if ((im->width == 1u && im->height == margin_px) ||
                 (im->width == margin_px && im->height == 1u))
            edges++;
    }
    CHECK(squares == 4u);
    CHECK(edges == 4u);

    size_t n = ws_shadow_layers(&shadow, window, alpha, layers);
    CHECK(n == WS_SHADOW_LAYERS);

    struct ws_rect want[ROLE_COUNT] = {
        {window.x - m, window.y - m, m, m},
        {window.x + window.width, window.y - m, m, m},
        {window.x - m, window.y + window.height, m, m},
        {window.x + window.width, window.y + window.height, m, m},
        {window.x, window.y - m, window.width, m},
        {window.x, window.y + window.height, window.width, m},
        {window.x - m, window.y, m, window.height},
        {window.x + window.width, window.y, m, window.height},
    };

    for (size_t i = 0; i < n; i++) {
        int found = -1;

        for (int k = 0; k < ROLE_COUNT; k++) {
            if (rect_equal(layers[i].bounds, want[k])) {
                found = k;
                break;
            }
        }
        CHECK(found >= 0);
        if (found >= 0) {
            CHECK(role[found] == NULL);
            role[found] = &layers[i];
        }
        CHECK(layers[i].alpha == alpha);
        CHECK(!layers[i].opaque);
        CHECK(ws_rect_valid(layers[i].bounds));
        CHECK(ws_rect_empty(ws_rect_intersect(layers[i].bounds, window)));
    }
    for (int k = 0; k < ROLE_COUNT; k++)
        CHECK(role[k] != NULL);

    for (int k = ROLE_TL; k <= ROLE_BR; k++) {
        CHECK(role[k]->image.width == margin_px);
        CHECK(role[k]->image.height == margin_px);
    }
    CHECK(role[ROLE_TOP]->image.width == 1u);
    CHECK(role[ROLE_TOP]->image.height == margin_px);
    CHECK(role[ROLE_BOTTOM]->image.width == 1u);
    CHECK(role[ROLE_BOTTOM]->image.height == margin_px);
    CHECK(role[ROLE_LEFT]->image.width == margin_px);
    CHECK(role[ROLE_LEFT]->image.height == 1u);
    CHECK(role[ROLE_RIGHT]->image.width == margin_px);
    CHECK(role[ROLE_RIGHT]->image.height == 1u);

    struct ws_rect grown = {window.x - m, window.y - m, window.width + 2 * m,
                            window.height + 2 * m};
    uint64_t area = (uint64_t)window.width * (uint64_t)window.height;
    CHECK(ws_rect_valid(grown));
    for (size_t i = 0; i < n; i++) {
        struct ws_rect r = layers[i].bounds;

        CHECK(r.x >= grown.x && r.y >= grown.y);
        CHECK((int64_t)r.x + r.width <= (int64_t)grown.x + grown.width);
        CHECK((int64_t)r.y + r.height <= (int64_t)grown.y + grown.height);
        area += (uint64_t)r.width * (uint64_t)r.height;
        for (size_t j = 0; j < i; j++)
            CHECK(ws_rect_empty(ws_rect_intersect(layers[i].bounds, layers[j].bounds)));
    }
    CHECK(area == (uint64_t)grown.width * (uint64_t)grown.height);

    for (size_t i = 0; i < n; i++) {
        check_colours(&layers[i].image);
        check_colours(&shadow.tiles[i]);
    }

    check_edge_monotone(&role[ROLE_TOP]->image, true, false);
    check_edge_monotone(&role[ROLE_BOTTOM]->image, true, true);
    check_edge_monotone(&role[ROLE_LEFT]->image, false, false);
    check_edge_monotone(&role[ROLE_RIGHT]->image, false, true);
    check_corner_monotone(&role[ROLE_TL]->image, false, false);
    check_corner_monotone(&role[ROLE_TR]->image, true, false);
    check_corner_monotone(&role[ROLE_BL]->image, false, true);
    check_corner_monotone(&role[ROLE_BR]->image, true, true);

    const struct ws_image *top = &role[ROLE_TOP]->image;
    const struct ws_image *bottom = &role[ROLE_BOTTOM]->image;
    const struct ws_image *left = &role[ROLE_LEFT]->image;
    const struct ws_image *right = &role[ROLE_RIGHT]->image;
    const struct ws_image *tl = &role[ROLE_TL]->image;
    const struct ws_image *tr = &role[ROLE_TR]->image;
    const struct ws_image *bl = &role[ROLE_BL]->image;
    const struct ws_image *br = &role[ROLE_BR]->image;

    for (uint32_t i = 0; i < margin_px; i++) {
        uint32_t p = image_pixel(top, 0, i);

        CHECK(p == image_pixel(bottom, 0, margin_px - 1u - i));
        CHECK(p == image_pixel(left, i, 0));
        CHECK(p == image_pixel(right, margin_px - 1u - i, 0));
    }
    for (uint32_t y = 0; y < margin_px; y++) {
        for (uint32_t x = 0; x < margin_px; x++) {
            uint32_t p = image_pixel(tl, x, y);

            CHECK(p == image_pixel(tr, margin_px - 1u - x, y));
            CHECK(p == image_pixel(bl, x, margin_px - 1u - y));
            CHECK(p == image_pixel(br, margin_px - 1u - x, margin_px - 1u - y));
        }
    }

    for (uint32_t i = 0; i < margin_px; i++) {
        unsigned a;

        a = image_alpha(top, 0, i);
        CHECK(absdiff(a, image_alpha(tl, margin_px - 1u, i)) <= 8u);
        CHECK(absdiff(a, image_alpha(tr, 0, i)) <= 8u);
        a = image_alpha(bottom, 0, i);
        CHECK(absdiff(a, image_alpha(bl, margin_px - 1u, i)) <= 8u);
        CHECK(absdiff(a, image_alpha(br, 0, i)) <= 8u);
        a = image_alpha(left, i, 0);
        CHECK(absdiff(a, image_alpha(tl, i, margin_px - 1u)) <= 8u);
        CHECK(absdiff(a, image_alpha(bl, i, 0)) <= 8u);
        a = image_alpha(right, i, 0);
        CHECK(absdiff(a, image_alpha(tr, i, margin_px - 1u)) <= 8u);
        CHECK(absdiff(a, image_alpha(br, i, 0)) <= 8u);
    }

    {
        struct ws_rect short_w = {10, 20, 47, 100};
        struct ws_rect short_h = {10, 20, 100, 47};
        struct ws_rect short_both = {10, 20, 47, 47};
        struct ws_rect just_w = {10, 20, 48, 100};
        struct ws_rect just_h = {10, 20, 100, 48};
        struct ws_layer scratch[WS_SHADOW_LAYERS];

        CHECK(ws_shadow_layers(&shadow, short_w, 0.5f, scratch) == 0);
        CHECK(ws_shadow_layers(&shadow, short_h, 0.5f, scratch) == 0);
        CHECK(ws_shadow_layers(&shadow, short_both, 0.5f, scratch) == 0);
        CHECK(ws_shadow_layers(&shadow, just_w, 0.5f, scratch) == WS_SHADOW_LAYERS);
        CHECK(ws_shadow_layers(&shadow, just_h, 0.5f, scratch) == WS_SHADOW_LAYERS);
        for (size_t i = 0; i < WS_SHADOW_LAYERS; i++)
            CHECK(scratch[i].alpha == 0.5f);
    }

    {
        struct ws_layer out[WS_SHADOW_LAYERS];

        CHECK(ws_shadow_layers(&shadow, window, 0.0f, out) == WS_SHADOW_LAYERS);
        for (size_t i = 0; i < WS_SHADOW_LAYERS; i++)
            CHECK(out[i].alpha == 0.0f);
        CHECK(ws_shadow_layers(&shadow, window, 0.375f, out) == WS_SHADOW_LAYERS);
        for (size_t i = 0; i < WS_SHADOW_LAYERS; i++)
            CHECK(out[i].alpha == 0.375f);
        CHECK(ws_shadow_layers(&shadow, window, 1.0f, out) == WS_SHADOW_LAYERS);
        for (size_t i = 0; i < WS_SHADOW_LAYERS; i++)
            CHECK(out[i].alpha == 1.0f);
    }

    {
        static const struct end_case {
            struct ws_rect r;
            size_t want;
        } cases[] = {
            {{-WS_COORD_MAX, 0, 48, 48}, 0},
            {{WS_COORD_MAX, 0, 48, 48}, 0},
            {{WS_COORD_MAX - 47, 0, 48, 48}, 0},
            {{0, -WS_COORD_MAX, 48, 48}, 0},
            {{0, WS_COORD_MAX, 48, 48}, 0},
            {{0, WS_COORD_MAX - 47, 48, 48}, 0},
            {{-WS_COORD_MAX + 48, 0, 48, 48}, WS_SHADOW_LAYERS},
            {{WS_COORD_MAX - 48, 0, 48, 48}, WS_SHADOW_LAYERS},
            {{0, -WS_COORD_MAX + 48, 48, 48}, WS_SHADOW_LAYERS},
            {{0, WS_COORD_MAX - 48, 48, 48}, WS_SHADOW_LAYERS},
            {{WS_COORD_MAX - 48, WS_COORD_MAX - 48, 48, 48}, WS_SHADOW_LAYERS},
            {{0, 0, WS_SIZE_MAX, 48}, WS_SHADOW_LAYERS},
            {{0, 0, 48, WS_SIZE_MAX}, WS_SHADOW_LAYERS},
            {{-WS_COORD_MAX, 0, WS_SIZE_MAX, 48}, 0},
            {{0, 0, WS_SIZE_MAX + 1, 48}, 0},
            {{INT32_MAX, 0, 48, 48}, 0},
            {{INT32_MIN, 0, 48, 48}, 0},
        };

        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            struct ws_layer out[WS_SHADOW_LAYERS];
            size_t count = ws_shadow_layers(&shadow, cases[c].r, 0.5f, out);

            CHECK(count == cases[c].want);
            if (count == 0)
                continue;
            for (size_t i = 0; i < count; i++) {
                CHECK(ws_rect_valid(out[i].bounds));
                CHECK(out[i].image.pixels != NULL);
                CHECK(out[i].image.row_bytes % sizeof(uint32_t) == 0);
            }
            {
                uint32_t pixel = 0;
                struct ws_image target = {&pixel, 1, 1, sizeof(uint32_t)};
                struct ws_rect display = {0, 0, 1, 1};
                struct ws_region none = {NULL, 0, 0};

                CHECK(ws_composite(&target, display, 1, out, count, &none, 0xff000000u,
                                   NULL) == WS_OK);
            }
        }
    }

    ws_shadow_free(&shadow);
}

static void check_bad_scales(void)
{
    struct ws_shadow shadow;

    memset(&shadow, 0x5a, sizeof(shadow));
    CHECK(ws_shadow_init(&shadow, 0) == WS_ERR_INVALID);
    ws_shadow_free(&shadow);
    memset(&shadow, 0xa5, sizeof(shadow));
    CHECK(ws_shadow_init(&shadow, 5) == WS_ERR_INVALID);
    ws_shadow_free(&shadow);
}

static void check_failed_allocation(void)
{
    struct ws_shadow shadow;
    unsigned before = shadow_alloc_calls;

    memset(&shadow, 0xa5, sizeof(shadow));
    shadow_fail_alloc = 1;
    CHECK(ws_shadow_init(&shadow, 3) == WS_ERR_NO_MEMORY);
    CHECK(shadow_alloc_calls == before + 1u);
    CHECK(shadow.memory == NULL);
    ws_shadow_free(&shadow);
    shadow_fail_alloc = 0;
    CHECK(ws_shadow_init(&shadow, 3) == WS_OK);
    ws_shadow_free(&shadow);
}

static void check_compose(void)
{
    enum { COMPOSE_W = 120, COMPOSE_H = 110, COMPOSE_SCALE = 2 };
    static uint32_t target[COMPOSE_W * COMPOSE_SCALE * COMPOSE_H * COMPOSE_SCALE];
    struct ws_rect display = {0, 0, COMPOSE_W, COMPOSE_H};
    struct ws_rect window = {30, 25, 60, 50};
    uint32_t window_colour = 0xffcc2233u;
    struct ws_image window_image = {&window_colour, 1, 1, sizeof(uint32_t)};
    struct ws_image target_image = {target, (uint32_t)(COMPOSE_W * COMPOSE_SCALE),
                                    (uint32_t)(COMPOSE_H * COMPOSE_SCALE),
                                    (size_t)(COMPOSE_W * COMPOSE_SCALE) * sizeof(uint32_t)};
    struct ws_layer layers[WS_SHADOW_LAYERS + 1u];
    struct ws_shadow shadow;
    struct ws_region damage = {NULL, 0, 0};
    struct ws_composite_stats stats;
    uint32_t background = 0xff102030u;

    CHECK(ws_shadow_init(&shadow, COMPOSE_SCALE) == WS_OK);
    layers[0].bounds = window;
    layers[0].image = window_image;
    layers[0].alpha = 1.0f;
    layers[0].opaque = true;
    size_t n = ws_shadow_layers(&shadow, window, 0.5f, layers + 1);
    CHECK(n == WS_SHADOW_LAYERS);
    CHECK(ws_region_add(&damage, display) == WS_OK);
    CHECK(ws_composite(&target_image, display, COMPOSE_SCALE, layers, n + 1u, &damage,
                       background, &stats) == WS_OK);
    CHECK(stats.pixels_written > 0);
    CHECK(stats.pixels_blended > 0);

    unsigned layer_alpha = (unsigned)((double)0.5f * 255.0 + 0.5);
    unsigned bg_r = (background >> 16) & 0xffu;
    unsigned bg_g = (background >> 8) & 0xffu;
    unsigned bg_b = background & 0xffu;
    uint32_t width_px = (uint32_t)(COMPOSE_W * COMPOSE_SCALE);
    uint32_t height_px = (uint32_t)(COMPOSE_H * COMPOSE_SCALE);

    for (uint32_t py = 0; py < height_px; py++) {
        for (uint32_t px = 0; px < width_px; px++) {
            uint32_t got = target[(size_t)py * width_px + px];
            uint32_t want = background;

            if ((int64_t)px >= (int64_t)window.x * COMPOSE_SCALE &&
                (int64_t)px < (int64_t)(window.x + window.width) * COMPOSE_SCALE &&
                (int64_t)py >= (int64_t)window.y * COMPOSE_SCALE &&
                (int64_t)py < (int64_t)(window.y + window.height) * COMPOSE_SCALE) {
                want = window_colour;
            } else {
                for (size_t i = 1; i <= n; i++) {
                    const struct ws_image *im = &layers[i].image;
                    int64_t left = ((int64_t)layers[i].bounds.x - display.x) * COMPOSE_SCALE;
                    int64_t top = ((int64_t)layers[i].bounds.y - display.y) * COMPOSE_SCALE;
                    int64_t right = left + (int64_t)layers[i].bounds.width * COMPOSE_SCALE;
                    int64_t bottom = top + (int64_t)layers[i].bounds.height * COMPOSE_SCALE;

                    if ((int64_t)px < left || (int64_t)px >= right || (int64_t)py < top ||
                        (int64_t)py >= bottom)
                        continue;
                    uint64_t dx = (uint64_t)((int64_t)px - left);
                    uint64_t dy = (uint64_t)((int64_t)py - top);
                    uint64_t drawn_w =
                        (uint64_t)(uint32_t)layers[i].bounds.width * COMPOSE_SCALE;
                    uint64_t drawn_h =
                        (uint64_t)(uint32_t)layers[i].bounds.height * COMPOSE_SCALE;
                    uint32_t sx = (uint32_t)(((2u * dx + 1u) * im->width) / (2u * drawn_w));
                    uint32_t sy = (uint32_t)(((2u * dy + 1u) * im->height) / (2u * drawn_h));
                    unsigned ia = image_alpha(im, sx, sy);
                    unsigned sa = (ia * layer_alpha + 127u) / 255u;
                    unsigned out_r = (bg_r * (255u - sa) + 127u) / 255u;
                    unsigned out_g = (bg_g * (255u - sa) + 127u) / 255u;
                    unsigned out_b = (bg_b * (255u - sa) + 127u) / 255u;

                    want = 0xff000000u | (out_r << 16) | (out_g << 8) | out_b;
                    break;
                }
            }
            CHECK(got == want);
        }
    }

    ws_region_free(&damage);
    ws_shadow_free(&shadow);
}

int main(void)
{
    check_bad_scales();
    check_failed_allocation();
    for (uint32_t scale = 1; scale <= 4; scale++)
        check_scale(scale);
    check_compose();
    printf("skylight_shadow: %lu checks, 0 failed\n", checks);
    return 0;
}

#else

#define FZ_REQUIRE(cond)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "fuzz invariant failed at %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

static uint8_t fz_byte(const uint8_t *data, size_t size, size_t *pos)
{
    if (*pos >= size)
        return 0;
    return data[(*pos)++];
}

static uint32_t fz_u32(const uint8_t *data, size_t size, size_t *pos)
{
    uint32_t value = 0;

    for (unsigned i = 0; i < 4u; i++)
        value |= (uint32_t)fz_byte(data, size, pos) << (8u * i);
    return value;
}

static int shadow_fuzz_input(const uint8_t *data, size_t size)
{
    struct ws_shadow shadow;
    struct ws_layer layers[WS_SHADOW_LAYERS];
    size_t pos = 0;
    uint32_t scale = (uint32_t)fz_byte(data, size, &pos) % 7u;
    int32_t x = (int32_t)fz_u32(data, size, &pos);
    int32_t y = (int32_t)fz_u32(data, size, &pos);
    int32_t width = (int32_t)(fz_u32(data, size, &pos) & 0x1fffffu);
    int32_t height = (int32_t)(fz_u32(data, size, &pos) & 0x1fffffu);
    float alpha = (float)fz_byte(data, size, &pos) / 255.0f;
    struct ws_rect bounds = {x, y, width, height};

    enum ws_status status = ws_shadow_init(&shadow, scale);
    if (scale < 1u || scale > 4u) {
        FZ_REQUIRE(status == WS_ERR_INVALID);
        ws_shadow_free(&shadow);
        return 0;
    }
    FZ_REQUIRE(status == WS_OK);
    FZ_REQUIRE(shadow.scale == scale);

    size_t n = ws_shadow_layers(&shadow, bounds, alpha, layers);
    FZ_REQUIRE(n == 0 || n == WS_SHADOW_LAYERS);
    if (n == WS_SHADOW_LAYERS) {
        for (size_t i = 0; i < n; i++) {
            const struct ws_image *im = &layers[i].image;

            FZ_REQUIRE(ws_rect_valid(layers[i].bounds));
            FZ_REQUIRE(layers[i].alpha == alpha);
            FZ_REQUIRE(!layers[i].opaque);
            FZ_REQUIRE(im->pixels != NULL);
            FZ_REQUIRE(im->width > 0 && im->height > 0);
            FZ_REQUIRE(im->row_bytes >= (size_t)im->width * sizeof(uint32_t));
            FZ_REQUIRE(im->row_bytes % sizeof(uint32_t) == 0);
            FZ_REQUIRE((uintptr_t)im->pixels % sizeof(uint32_t) == 0);
            (void)image_pixel(im, 0, 0);
            (void)image_pixel(im, im->width - 1u, im->height - 1u);
            for (size_t j = 0; j < i; j++)
                FZ_REQUIRE(ws_rect_empty(ws_rect_intersect(layers[i].bounds, layers[j].bounds)));
        }
        {
            uint32_t pixel = 0;
            struct ws_image target = {&pixel, 1, 1, sizeof(uint32_t)};
            struct ws_rect display = {0, 0, 1, 1};
            struct ws_region none = {NULL, 0, 0};

            FZ_REQUIRE(ws_composite(&target, display, 1, layers, n, &none, 0xff000000u,
                                    NULL) == WS_OK);
        }
    }
    ws_shadow_free(&shadow);
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return shadow_fuzz_input(data, size);
}

#if defined(WS_SHADOW_FUZZ_STANDALONE)
static uint32_t fz_step(uint32_t *state)
{
    uint32_t x = *state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

int main(int argc, char **argv)
{
    unsigned long iterations = 1500u;
    uint8_t buf[64];
    uint32_t state = 0x9e3779b9u;

    if (argc > 1)
        iterations = strtoul(argv[1], NULL, 10);
    for (unsigned long it = 0; it < iterations; it++) {
        size_t len = 1u + (size_t)(fz_step(&state) % (uint32_t)sizeof(buf));

        for (size_t i = 0; i < len; i++)
            buf[i] = (uint8_t)(fz_step(&state) >> 24);
        if (shadow_fuzz_input(buf, len) != 0)
            return 1;
    }
    printf("skylight_shadow-fuzz: %lu iterations, 0 failures\n", iterations);
    return 0;
}
#endif

#endif
