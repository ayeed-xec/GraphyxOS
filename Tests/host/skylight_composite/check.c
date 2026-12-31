// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Host checks for the software compositor against a slow pixel-by-pixel renderer written
 * from the formulas in ws_composite.h. Every expected pixel comes from those formulas,
 * never from ws_composite.c.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ws_composite.h"
#include "ws_cover.h"
#include "ws_region.h"

#define MAX_LAYERS 8u
#define MAX_DAMAGE 4u
#define GUARD_BYTES 32u
#define CANARY 0xa5u
#define RANDOM_SCENES 200u
#define FIXED_SEED 0x243f6a8885a308d3ULL

static unsigned long checks;
static unsigned long plain_scenes;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static void *xmalloc(size_t bytes)
{
    void *p = malloc(bytes);
    if (p == NULL) {
        fprintf(stderr, "check: out of memory\n");
        exit(1);
    }
    return p;
}

// --- test allocation fault injection ------------------------------------------------

// The library objects are compiled with -Drealloc=ws_test_realloc, so the test can make
// a chosen allocation fail. Normal runs pass straight through.
static unsigned long alloc_calls;
static unsigned long alloc_fail_at;

// The library this test links calls ws_test_work(1) for each planned piece.
static unsigned long long lib_work;

void ws_test_work(unsigned long n);

void ws_test_work(unsigned long n)
{
    lib_work += n;
}

// Library export, see ws_composite.c. Hosted only: no caller in the window server.
void ws_composite_force_plain(int enable);
void ws_composite_force_sweep(int enable);

void *ws_test_malloc(size_t size);

void *ws_test_realloc(void *ptr, size_t size);

void *ws_test_realloc(void *ptr, size_t size)
{
    alloc_calls++;
    if (alloc_fail_at != 0 && alloc_calls >= alloc_fail_at)
        return NULL;
    return realloc(ptr, size);
}

void *ws_test_malloc(size_t size)
{
    return ws_test_realloc(NULL, size);
}

// --- deterministic random numbers ---------------------------------------------------

static uint64_t rng_state;

static void rng_seed(uint64_t seed)
{
    rng_state = seed;
}

static uint64_t rng_next(void)
{
    uint64_t z = (rng_state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static uint32_t rng_range(uint32_t n)
{
    return (uint32_t)(rng_next() % (uint64_t)n);
}

#if !defined(WS_LIBFUZZER) && !defined(WS_FUZZ_STANDALONE)
static float float_from_bits(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}
#endif

// --- images with canary padding -----------------------------------------------------

struct mem_image {
    struct ws_image img;
    unsigned char *mem;
    unsigned char *before;
    size_t bytes;
};

static uint32_t *image_row(const struct ws_image *img, uint32_t y)
{
    unsigned char *row = (unsigned char *)img->pixels + (size_t)y * img->row_bytes;
    return (uint32_t *)(void *)row;
}

static const uint32_t *image_row_const(const struct ws_image *img, uint32_t y)
{
    const unsigned char *row = (const unsigned char *)img->pixels + (size_t)y * img->row_bytes;
    return (const uint32_t *)(const void *)row;
}

static void mem_image_create(struct mem_image *m, uint32_t width, uint32_t height, size_t row_bytes)
{
    memset(m, 0, sizeof(*m));
    m->img.width = width;
    m->img.height = height;
    m->img.row_bytes = row_bytes;
    m->bytes = row_bytes * (size_t)height + GUARD_BYTES;
    m->mem = xmalloc(m->bytes);
    memset(m->mem, CANARY, m->bytes);
    m->img.pixels = m->mem;
    for (uint32_t y = 0; y < height; y++) {
        uint32_t *row = image_row(&m->img, y);
        for (uint32_t x = 0; x < width; x++) {
            uint32_t value = (uint32_t)(rng_next() >> 16);
            if (rng_range(4u) == 0u) {
                uint32_t alpha = rng_range(32u);
                value = (alpha << 24) | (0x00808080u | (value & 0x007f7f7fu));
            }
            row[x] = value;
        }
    }
    m->before = xmalloc(m->bytes);
    memcpy(m->before, m->mem, m->bytes);
}

#if !defined(WS_LIBFUZZER) && !defined(WS_FUZZ_STANDALONE)
static void mem_image_restore(struct mem_image *m)
{
    memcpy(m->mem, m->before, m->bytes);
}
#endif

static void mem_image_destroy(struct mem_image *m)
{
    free(m->mem);
    free(m->before);
    memset(m, 0, sizeof(*m));
}

static bool padding_intact(const struct mem_image *m)
{
    for (uint32_t y = 0; y < m->img.height; y++) {
        const unsigned char *row =
            (const unsigned char *)m->img.pixels + (size_t)y * m->img.row_bytes;
        for (size_t x = (size_t)m->img.width * 4u; x < m->img.row_bytes; x++) {
            if (row[x] != CANARY)
                return false;
        }
    }
    size_t used = m->img.row_bytes * (size_t)m->img.height;
    for (size_t i = used; i < m->bytes; i++) {
        if (m->mem[i] != CANARY)
            return false;
    }
    return true;
}

// --- slow reference renderer --------------------------------------------------------

static bool ref_intersect(struct ws_rect a, struct ws_rect b, struct ws_rect *out)
{
    int64_t left = (int64_t)a.x > (int64_t)b.x ? (int64_t)a.x : (int64_t)b.x;
    int64_t top = (int64_t)a.y > (int64_t)b.y ? (int64_t)a.y : (int64_t)b.y;
    int64_t right_a = (int64_t)a.x + a.width;
    int64_t right_b = (int64_t)b.x + b.width;
    int64_t bottom_a = (int64_t)a.y + a.height;
    int64_t bottom_b = (int64_t)b.y + b.height;
    int64_t right = right_a < right_b ? right_a : right_b;
    int64_t bottom = bottom_a < bottom_b ? bottom_a : bottom_b;
    if (right <= left || bottom <= top)
        return false;
    out->x = (int32_t)left;
    out->y = (int32_t)top;
    out->width = (int32_t)(right - left);
    out->height = (int32_t)(bottom - top);
    return true;
}

static uint32_t ref_alpha_byte(float alpha)
{
    return (uint32_t)((double)alpha * 255.0 + 0.5);
}

static uint32_t ref_round_mul(uint32_t value, uint32_t by)
{
    return (value * by + 127u) / 255u;
}

static uint32_t ref_scale_pixel(uint32_t s, uint32_t a)
{
    uint32_t b = ref_round_mul(s & 255u, a);
    uint32_t g = ref_round_mul((s >> 8) & 255u, a);
    uint32_t r = ref_round_mul((s >> 16) & 255u, a);
    uint32_t al = ref_round_mul((s >> 24) & 255u, a);
    return (al << 24) | (r << 16) | (g << 8) | b;
}

static uint32_t ref_clamp(uint32_t v)
{
    return v > 255u ? 255u : v;
}

static uint32_t ref_blend(uint32_t under, uint32_t source, uint32_t alpha, bool opaque)
{
    uint32_t s = opaque ? (source | 0xff000000u) : source;
    uint32_t sp = ref_scale_pixel(s, alpha);
    uint32_t rest = 255u - ((sp >> 24) & 255u);
    uint32_t b = ref_clamp((sp & 255u) + ref_round_mul(under & 255u, rest));
    uint32_t g = ref_clamp(((sp >> 8) & 255u) + ref_round_mul((under >> 8) & 255u, rest));
    uint32_t r = ref_clamp(((sp >> 16) & 255u) + ref_round_mul((under >> 16) & 255u, rest));
    uint32_t al = ref_clamp(((sp >> 24) & 255u) + ref_round_mul((under >> 24) & 255u, rest));
    return (al << 24) | (r << 16) | (g << 8) | b;
}

static bool ref_layer_bounds(const struct ws_layer *layer, struct ws_rect display, uint32_t scale,
                             uint32_t tx, uint32_t ty)
{
    if (layer->image.pixels == NULL)
        return false;
    int64_t x0 = ((int64_t)layer->bounds.x - display.x) * scale;
    int64_t y0 = ((int64_t)layer->bounds.y - display.y) * scale;
    int64_t dw = (int64_t)layer->bounds.width * scale;
    int64_t dh = (int64_t)layer->bounds.height * scale;
    int64_t dx = (int64_t)tx - x0;
    int64_t dy = (int64_t)ty - y0;
    return dx >= 0 && dy >= 0 && dx < dw && dy < dh;
}

static bool ref_layer_pixel(const struct ws_layer *layer, struct ws_rect display, uint32_t scale,
                            uint32_t tx, uint32_t ty, uint32_t *out)
{
    if (!ref_layer_bounds(layer, display, scale, tx, ty))
        return false;
    int64_t x0 = ((int64_t)layer->bounds.x - display.x) * scale;
    int64_t y0 = ((int64_t)layer->bounds.y - display.y) * scale;
    uint64_t dw = (uint64_t)((int64_t)layer->bounds.width * scale);
    uint64_t dh = (uint64_t)((int64_t)layer->bounds.height * scale);
    uint64_t dx = (uint64_t)((int64_t)tx - x0);
    uint64_t dy = (uint64_t)((int64_t)ty - y0);
    uint64_t sx = ((2u * dx + 1u) * layer->image.width) / (2u * dw);
    uint64_t sy = ((2u * dy + 1u) * layer->image.height) / (2u * dh);
    *out = image_row_const(&layer->image, (uint32_t)sy)[(size_t)sx];
    return true;
}

static bool ref_covers(const struct ws_layer *layer, struct ws_rect display, uint32_t scale,
                       uint32_t tx, uint32_t ty)
{
    return layer->opaque && ref_alpha_byte(layer->alpha) == 255u &&
           ref_layer_bounds(layer, display, scale, tx, ty);
}

static void ref_render(const struct ws_image *target, struct ws_rect display, uint32_t scale,
                       const struct ws_layer *layers, size_t layer_count,
                       const struct ws_rect *damage, size_t damage_count, uint32_t background,
                       unsigned char *out_mem, struct ws_composite_stats *stats)
{
    uint64_t written = 0;
    uint64_t blended = 0;
    for (size_t d = 0; d < damage_count; d++) {
        struct ws_rect clip;
        if (!ref_intersect(damage[d], display, &clip))
            continue;
        uint32_t x0 = (uint32_t)(clip.x - display.x) * scale;
        uint32_t y0 = (uint32_t)(clip.y - display.y) * scale;
        uint32_t w = (uint32_t)clip.width * scale;
        uint32_t h = (uint32_t)clip.height * scale;
        for (uint32_t oy = 0; oy < h; oy++) {
            for (uint32_t ox = 0; ox < w; ox++) {
                uint32_t tx = x0 + ox;
                uint32_t ty = y0 + oy;
                size_t cover = layer_count;
                for (size_t i = 0; i < layer_count; i++) {
                    if (ref_covers(&layers[i], display, scale, tx, ty)) {
                        cover = i;
                        break;
                    }
                }
                uint32_t current;
                if (cover < layer_count) {
                    uint32_t src = 0;
                    (void)ref_layer_pixel(&layers[cover], display, scale, tx, ty, &src);
                    current = src | 0xff000000u;
                    written++;
                    for (size_t k = cover; k-- > 0;) {
                        uint32_t pix = 0;
                        uint32_t a = ref_alpha_byte(layers[k].alpha);
                        if (a == 0u || !ref_layer_pixel(&layers[k], display, scale, tx, ty, &pix))
                            continue;
                        current = ref_blend(current, pix, a, layers[k].opaque);
                        written++;
                        blended++;
                    }
                }
                else {
                    current = background | 0xff000000u;
                    written++;
                    for (size_t k = layer_count; k-- > 0;) {
                        uint32_t pix = 0;
                        uint32_t a = ref_alpha_byte(layers[k].alpha);
                        if (a == 0u || !ref_layer_pixel(&layers[k], display, scale, tx, ty, &pix))
                            continue;
                        current = ref_blend(current, pix, a, layers[k].opaque);
                        written++;
                        blended++;
                    }
                }
                unsigned char *row = out_mem + (size_t)ty * target->row_bytes;
                ((uint32_t *)(void *)row)[tx] = current;
            }
        }
    }
    if (stats != NULL) {
        stats->pixels_written = written;
        stats->pixels_blended = blended;
    }
}

// --- random scenes ------------------------------------------------------------------

struct random_scene {
    struct ws_rect display;
    uint32_t scale;
    struct mem_image target;
    size_t layer_count;
    struct ws_layer layers[MAX_LAYERS];
    struct mem_image images[MAX_LAYERS];
    struct ws_rect damage_rects[MAX_DAMAGE];
    struct ws_region damage;
    uint32_t background;
};

static void random_scene_free(struct random_scene *sc)
{
    mem_image_destroy(&sc->target);
    for (size_t i = 0; i < sc->layer_count; i++) {
        if (sc->images[i].mem != NULL)
            mem_image_destroy(&sc->images[i]);
    }
    memset(sc, 0, sizeof(*sc));
}

static void random_scene_build(struct random_scene *sc)
{
    memset(sc, 0, sizeof(*sc));
    sc->display.x = (int32_t)rng_range(81u) - 40;
    sc->display.y = (int32_t)rng_range(81u) - 40;
    sc->display.width = (int32_t)(1u + rng_range(8u));
    sc->display.height = (int32_t)(1u + rng_range(8u));
    sc->scale = 1u + rng_range(4u);
    uint32_t pw = (uint32_t)sc->display.width * sc->scale;
    uint32_t ph = (uint32_t)sc->display.height * sc->scale;
    size_t tpad = (size_t)rng_range(4u) * 4u;
    mem_image_create(&sc->target, pw, ph, (size_t)pw * 4u + tpad);

    sc->layer_count = (size_t)rng_range(MAX_LAYERS + 1u);
    for (size_t i = 0; i < sc->layer_count; i++) {
        struct ws_layer *layer = &sc->layers[i];
        layer->bounds.width = (int32_t)rng_range(9u);
        layer->bounds.height = (int32_t)rng_range(9u);
        layer->bounds.x = sc->display.x + (int32_t)rng_range((uint32_t)sc->display.width + 9u) - 4;
        layer->bounds.y = sc->display.y + (int32_t)rng_range((uint32_t)sc->display.height + 9u) - 4;
        uint32_t pick = rng_range(8u);
        if (pick == 0u)
            layer->alpha = 0.0f;
        else if (pick == 1u)
            layer->alpha = 1.0f;
        else if (pick == 2u)
            layer->alpha = 0.5f;
        else if (pick == 3u)
            layer->alpha = 0.25f;
        else if (pick == 4u)
            layer->alpha = 0.75f;
        else
            layer->alpha = (float)rng_range(256u) / 255.0f;
        layer->opaque = rng_range(2u) != 0u;
        if (rng_range(10u) == 0u)
            continue;
        uint32_t iw;
        uint32_t ih;
        if (layer->bounds.width > 0 && layer->bounds.height > 0 && rng_range(3u) == 0u) {
            iw = (uint32_t)layer->bounds.width * sc->scale;
            ih = (uint32_t)layer->bounds.height * sc->scale;
        }
        else {
            iw = 1u + rng_range(12u);
            ih = 1u + rng_range(12u);
        }
        size_t ipad = (size_t)rng_range(4u) * 4u;
        mem_image_create(&sc->images[i], iw, ih, (size_t)iw * 4u + ipad);
        layer->image = sc->images[i].img;
    }

    uint32_t wanted = rng_range(MAX_DAMAGE + 1u);
    size_t nd = 0;
    for (uint32_t attempt = 0; attempt < 16u && nd < (size_t)wanted; attempt++) {
        struct ws_rect r;
        if (rng_range(16u) == 0u) {
            r = (struct ws_rect){-100000000, -100000000, 200000000, 200000000};
        }
        else {
            r.x = sc->display.x + (int32_t)rng_range((uint32_t)sc->display.width + 7u) - 3;
            r.y = sc->display.y + (int32_t)rng_range((uint32_t)sc->display.height + 7u) - 3;
            r.width = (int32_t)rng_range((uint32_t)sc->display.width + 2u);
            r.height = (int32_t)rng_range((uint32_t)sc->display.height + 2u);
        }
        bool overlaps = false;
        for (size_t k = 0; k < nd; k++) {
            struct ws_rect tmp;
            if (ref_intersect(r, sc->damage_rects[k], &tmp))
                overlaps = true;
        }
        if (!overlaps)
            sc->damage_rects[nd++] = r;
    }
    sc->damage.rects = nd > 0 ? sc->damage_rects : NULL;
    sc->damage.count = nd;
    sc->damage.capacity = nd;
    sc->background = 0xff000000u | rng_range(0x01000000u);
}

#if !defined(WS_LIBFUZZER) && !defined(WS_FUZZ_STANDALONE)
static void check_reference_scene(const struct mem_image *target, struct ws_rect display,
                                  uint32_t scale, const struct ws_layer *layers, size_t layer_count,
                                  struct ws_rect *damage, size_t damage_count, uint32_t background)
{
    mem_image_restore((struct mem_image *)target);
    struct ws_region region = {damage, damage_count, damage_count};
    unsigned char *ref_mem = xmalloc(target->bytes);
    memcpy(ref_mem, target->before, target->bytes);
    struct ws_composite_stats expected = {0, 0};
    ref_render(&target->img, display, scale, layers, layer_count, damage, damage_count, background,
               ref_mem, &expected);
    struct ws_composite_stats stats = {7, 7};
    enum ws_status status = ws_composite(&target->img, display, scale, layers, layer_count, &region,
                                         background, &stats, NULL);
    CHECK(status == WS_OK);
    CHECK(memcmp(target->mem, ref_mem, target->bytes) == 0);
    CHECK(padding_intact(target));
    CHECK(stats.pixels_written == expected.pixels_written &&
          stats.pixels_blended == expected.pixels_blended);
    free(ref_mem);
}
#endif

static void run_random_scene(void)
{
    struct random_scene sc;
    random_scene_build(&sc);
    unsigned char *ref_mem = xmalloc(sc.target.bytes);
    memcpy(ref_mem, sc.target.before, sc.target.bytes);
    struct ws_composite_stats expected = {0, 0};
    ref_render(&sc.target.img, sc.display, sc.scale, sc.layers, sc.layer_count, sc.damage.rects,
               sc.damage.count, sc.background, ref_mem, &expected);
    struct ws_composite_stats stats = {7, 7};
    enum ws_status status = ws_composite(&sc.target.img, sc.display, sc.scale, sc.layers,
                                         sc.layer_count, &sc.damage, sc.background, &stats, NULL);
    CHECK(status == WS_OK);
    CHECK(memcmp(sc.target.mem, ref_mem, sc.target.bytes) == 0);
    CHECK(padding_intact(&sc.target));
    bool images_ok = true;
    for (size_t i = 0; i < sc.layer_count; i++) {
        if (sc.images[i].mem != NULL &&
            memcmp(sc.images[i].mem, sc.images[i].before, sc.images[i].bytes) != 0)
            images_ok = false;
    }
    CHECK(images_ok);
    CHECK(stats.pixels_written == expected.pixels_written &&
          stats.pixels_blended == expected.pixels_blended);

    // The same scene forced through the plain kernels must paint the very same bytes.
    // Not counted in `checks`: the suite's summary count is pinned by test.toml.
    memcpy(sc.target.mem, sc.target.before, sc.target.bytes);
    ws_composite_force_plain(1);
    struct ws_composite_stats plain_stats = {0, 0};
    status = ws_composite(&sc.target.img, sc.display, sc.scale, sc.layers, sc.layer_count,
                          &sc.damage, sc.background, &plain_stats, NULL);
    ws_composite_force_plain(0);
    if (status != WS_OK || memcmp(sc.target.mem, ref_mem, sc.target.bytes) != 0 ||
        plain_stats.pixels_written != expected.pixels_written ||
        plain_stats.pixels_blended != expected.pixels_blended || !padding_intact(&sc.target)) {
        fprintf(stderr, "FAIL %s:%d: plain path pixels differ from the vector path\n", __FILE__,
                __LINE__);
        exit(1);
    }
    plain_scenes++;

    // And by the sweep. It stores a pixel for one covering layer at most, as before, and
    // see-through ones also where they are hidden.
    memcpy(sc.target.mem, sc.target.before, sc.target.bytes);
    ws_composite_force_sweep(1);
    struct ws_composite_stats swept = {0, 0};
    status = ws_composite(&sc.target.img, sc.display, sc.scale, sc.layers, sc.layer_count,
                          &sc.damage, sc.background, &swept, NULL);
    ws_composite_force_sweep(0);
    uint64_t glass = 0;
    for (size_t d = 0; d < sc.damage.count; d++) {
        for (size_t i = 0; i < sc.layer_count; i++) {
            const struct ws_layer *layer = &sc.layers[i];
            struct ws_rect part;
            uint32_t alpha = ref_alpha_byte(layer->alpha);
            if (layer->image.pixels != NULL && alpha != 0 && !(layer->opaque && alpha == 255) &&
                ref_intersect(sc.damage.rects[d], sc.display, &part) &&
                ref_intersect(part, layer->bounds, &part))
                glass += (uint64_t)part.width * (uint64_t)part.height * sc.scale * sc.scale;
        }
    }
    CHECK(status == WS_OK && memcmp(sc.target.mem, ref_mem, sc.target.bytes) == 0);
    CHECK(padding_intact(&sc.target));
    CHECK(swept.pixels_written - swept.pixels_blended <=
          expected.pixels_written - expected.pixels_blended);
    CHECK(swept.pixels_blended <= glass);
    free(ref_mem);
    random_scene_free(&sc);
}

// --- invalid arguments --------------------------------------------------------------
#if !defined(WS_LIBFUZZER) && !defined(WS_FUZZ_STANDALONE)

static void test_invalid_arguments(void)
{
    rng_seed(FIXED_SEED ^ 0x1111ULL);
    struct mem_image target;
    mem_image_create(&target, 8, 6, 40);
    struct mem_image image;
    mem_image_create(&image, 8, 6, 32);
    struct ws_rect display = {10, -5, 4, 3};
    struct ws_rect dmg_rect = {10, -5, 4, 3};
    struct ws_region damage = {&dmg_rect, 1, 1};
    struct ws_layer layer = {0};
    layer.bounds = (struct ws_rect){10, -5, 4, 3};
    layer.image = image.img;
    layer.alpha = 0.5f;
    layer.opaque = false;
    struct ws_layer bad_layers[2] = {layer, layer};
    uint32_t background = 0xff203040u;

    // Sanity: the base arguments are accepted and match the reference.
    check_reference_scene(&target, display, 2, &layer, 1, &dmg_rect, 1, background);

    struct ws_image bad_target;
    struct ws_rect bad_display;
    struct ws_layer bad_layer;
    struct ws_rect bad_damage;
    struct ws_region bad_region;
    uint32_t bad_scale;

#define expect_invalid(tgt, disp, sc, ls, cnt, reg)                                                \
    do {                                                                                           \
        mem_image_restore(&target);                                                                \
        enum ws_status st =                                                                        \
            ws_composite((tgt), (disp), (sc), (ls), (cnt), (reg), background, NULL, NULL);         \
        CHECK(st == WS_ERR_INVALID);                                                               \
        CHECK(memcmp(target.mem, target.before, target.bytes) == 0);                               \
    } while (0)

    expect_invalid(NULL, display, 2, &layer, 1, &damage);
    expect_invalid(&target.img, display, 2, &layer, 1, NULL);
    expect_invalid(&target.img, display, 2, NULL, 1, &damage);
    bad_region = (struct ws_region){NULL, 1, 1};
    expect_invalid(&target.img, display, 2, &layer, 1, &bad_region);

    bad_scale = 0;
    expect_invalid(&target.img, display, bad_scale, &layer, 1, &damage);
    bad_scale = 5;
    expect_invalid(&target.img, display, bad_scale, &layer, 1, &damage);

    bad_display = display;
    bad_display.x = WS_COORD_MAX + 1;
    expect_invalid(&target.img, bad_display, 2, &layer, 1, &damage);
    bad_display = display;
    bad_display.x = -WS_COORD_MAX - 1;
    expect_invalid(&target.img, bad_display, 2, &layer, 1, &damage);
    bad_display = display;
    bad_display.width = WS_SIZE_MAX + 1;
    expect_invalid(&target.img, bad_display, 2, &layer, 1, &damage);
    bad_display = display;
    bad_display.width = -1;
    expect_invalid(&target.img, bad_display, 2, &layer, 1, &damage);
    bad_display = display;
    bad_display.height = -1;
    expect_invalid(&target.img, bad_display, 2, &layer, 1, &damage);

    bad_target = target.img;
    bad_target.width = 7;
    expect_invalid(&bad_target, display, 2, &layer, 1, &damage);
    bad_target = target.img;
    bad_target.height = 5;
    expect_invalid(&bad_target, display, 2, &layer, 1, &damage);
    bad_target = target.img;
    bad_target.pixels = NULL;
    expect_invalid(&bad_target, display, 2, &layer, 1, &damage);
    bad_target = target.img;
    bad_target.row_bytes = 41;
    expect_invalid(&bad_target, display, 2, &layer, 1, &damage);
    bad_target = target.img;
    bad_target.row_bytes = 28;
    expect_invalid(&bad_target, display, 2, &layer, 1, &damage);

    unsigned char *misaligned = xmalloc(target.bytes + 4u);
    memcpy(misaligned + 1, target.before, target.bytes);
    unsigned char *mis_snapshot = xmalloc(target.bytes);
    memcpy(mis_snapshot, misaligned + 1, target.bytes);
    bad_target = target.img;
    bad_target.pixels = misaligned + 1;
    expect_invalid(&bad_target, display, 2, &layer, 1, &damage);
    CHECK(memcmp(misaligned + 1, mis_snapshot, target.bytes) == 0);
    free(misaligned);
    free(mis_snapshot);

    // A target whose row_bytes * height overflows size_t is refused.
    bad_display = (struct ws_rect){0, 0, 4, 3};
    bad_target = target.img;
    bad_target.width = 4;
    bad_target.height = 3;
    bad_target.row_bytes = (SIZE_MAX / 2u) & ~(size_t)3u;
    expect_invalid(&bad_target, bad_display, 1, &layer, 1, &damage);

    bad_layer = layer;
    bad_layer.bounds.x = WS_COORD_MAX + 1;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.bounds.x = -WS_COORD_MAX - 1;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.bounds.width = -1;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.bounds.width = WS_SIZE_MAX + 1;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.bounds.height = -1;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.alpha = -0.1f;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.alpha = 1.1f;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.alpha = float_from_bits(0x7fc00000u);
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.alpha = float_from_bits(0x7f800000u);
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.alpha = float_from_bits(0xff800000u);
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layers[0] = layer;
    bad_layers[1] = layer;
    bad_layers[1].alpha = -1.0f;
    expect_invalid(&target.img, display, 2, bad_layers, 2, &damage);

    bad_layer = layer;
    bad_layer.image.width = 0;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.image.height = 0;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.image.row_bytes = 30;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.image.row_bytes = 28;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.image.width = UINT32_MAX;
    bad_layer.image.row_bytes = 32;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    bad_layer = layer;
    bad_layer.image.width = 1;
    bad_layer.image.height = 3;
    bad_layer.image.row_bytes = (SIZE_MAX / 2u) & ~(size_t)3u;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);

    unsigned char *mis_image = xmalloc(image.bytes + 4u);
    memcpy(mis_image + 1, image.before, image.bytes);
    bad_layer = layer;
    bad_layer.image.pixels = mis_image + 1;
    expect_invalid(&target.img, display, 2, &bad_layer, 1, &damage);
    CHECK(memcmp(mis_image + 1, image.before, image.bytes) == 0);
    free(mis_image);

    bad_damage = dmg_rect;
    bad_damage.width = -1;
    bad_region = (struct ws_region){&bad_damage, 1, 1};
    expect_invalid(&target.img, display, 2, &layer, 1, &bad_region);
    bad_damage = dmg_rect;
    bad_damage.height = -1;
    bad_region = (struct ws_region){&bad_damage, 1, 1};
    expect_invalid(&target.img, display, 2, &layer, 1, &bad_region);
    bad_damage = (struct ws_rect){INT32_MAX, 0, 1, 1};
    bad_region = (struct ws_region){&bad_damage, 1, 1};
    expect_invalid(&target.img, display, 2, &layer, 1, &bad_region);
    bad_damage = (struct ws_rect){0, INT32_MAX, 1, 1};
    bad_region = (struct ws_region){&bad_damage, 1, 1};
    expect_invalid(&target.img, display, 2, &layer, 1, &bad_region);
    bad_damage = (struct ws_rect){1, 0, INT32_MAX, 1};
    bad_region = (struct ws_region){&bad_damage, 1, 1};
    expect_invalid(&target.img, display, 2, &layer, 1, &bad_region);

#undef expect_invalid

    mem_image_destroy(&target);
    mem_image_destroy(&image);
}

// --- specific valid cases -----------------------------------------------------------

static void test_empty_and_offscreen_damage(void)
{
    rng_seed(FIXED_SEED ^ 0x2222ULL);
    struct mem_image target;
    mem_image_create(&target, 8, 6, 40);
    struct mem_image image;
    mem_image_create(&image, 8, 6, 32);
    struct ws_rect display = {10, -5, 4, 3};
    struct ws_layer layer = {0};
    layer.bounds = (struct ws_rect){10, -5, 4, 3};
    layer.image = image.img;
    layer.alpha = 0.8f;
    layer.opaque = false;

    uint32_t background = 0xff102030u;
    struct ws_region empty = {NULL, 0, 0};
    struct ws_composite_stats stats = {7, 7};
    mem_image_restore(&target);
    enum ws_status status =
        ws_composite(&target.img, display, 2, &layer, 1, &empty, background, &stats, NULL);
    CHECK(status == WS_OK);
    CHECK(memcmp(target.mem, target.before, target.bytes) == 0);
    CHECK(stats.pixels_written == 0 && stats.pixels_blended == 0);

    struct ws_rect off = {1000, 1000, 10, 10};
    struct ws_region off_region = {&off, 1, 1};
    mem_image_restore(&target);
    stats = (struct ws_composite_stats){7, 7};
    status =
        ws_composite(&target.img, display, 2, &layer, 1, &off_region, background, &stats, NULL);
    CHECK(status == WS_OK);
    CHECK(memcmp(target.mem, target.before, target.bytes) == 0);
    CHECK(stats.pixels_written == 0 && stats.pixels_blended == 0);

    // An all-zero region with no layers draws only the background in the damage.
    struct ws_rect whole = display;
    check_reference_scene(&target, display, 2, NULL, 0, &whole, 1, background);

    mem_image_destroy(&target);
    mem_image_destroy(&image);
}

static void test_hidden_layers_and_null_stats(void)
{
    rng_seed(FIXED_SEED ^ 0x3333ULL);
    struct ws_rect display = {0, 0, 6, 4};
    uint32_t scale = 2;
    struct mem_image target;
    mem_image_create(&target, 12, 8, 12 * 4 + 8);
    struct mem_image top_img;
    mem_image_create(&top_img, 12, 8, 48);
    struct mem_image mid_img;
    mem_image_create(&mid_img, 12, 8, 48);
    struct mem_image bottom_img;
    mem_image_create(&bottom_img, 12, 8, 48);
    struct ws_layer layers[5] = {{.alpha = 0}};
    layers[0].bounds = display;
    layers[0].alpha = 0.9f;
    layers[0].opaque = true; // pixels NULL, draws nothing
    layers[1].bounds = display;
    layers[1].image = top_img.img;
    layers[1].alpha = 0.0f; // zero alpha, costs nothing
    layers[1].opaque = false;
    layers[2].bounds = display;
    layers[2].image = top_img.img;
    layers[2].alpha = 1.0f;
    layers[2].opaque = true; // covers everything below
    layers[3].bounds = display;
    layers[3].image = mid_img.img;
    layers[3].alpha = 0.5f;
    layers[3].opaque = false;
    layers[4].bounds = display;
    layers[4].image = bottom_img.img;
    layers[4].alpha = 1.0f;
    layers[4].opaque = true;
    struct ws_rect dmg = display;
    uint32_t background = 0xff405060u;

    mem_image_restore(&target);
    struct ws_region region = {&dmg, 1, 1};
    unsigned char *ref_mem = xmalloc(target.bytes);
    memcpy(ref_mem, target.before, target.bytes);
    struct ws_composite_stats expected = {0, 0};
    ref_render(&target.img, display, scale, layers, 5, &dmg, 1, background, ref_mem, &expected);
    struct ws_composite_stats stats = {0, 0};
    enum ws_status status =
        ws_composite(&target.img, display, scale, layers, 5, &region, background, &stats, NULL);
    CHECK(status == WS_OK);
    CHECK(memcmp(target.mem, ref_mem, target.bytes) == 0);
    CHECK(stats.pixels_written == 96 && stats.pixels_blended == 0);
    CHECK(stats.pixels_written == expected.pixels_written &&
          stats.pixels_blended == expected.pixels_blended);
    free(ref_mem);

    // Only the translucent layer: background plus one blended store per pixel.
    mem_image_restore(&target);
    stats = (struct ws_composite_stats){0, 0};
    status =
        ws_composite(&target.img, display, scale, &layers[3], 1, &region, background, &stats, NULL);
    CHECK(status == WS_OK);
    CHECK(stats.pixels_written == 192 && stats.pixels_blended == 96);

    // stats may be NULL.
    mem_image_restore(&target);
    ref_mem = xmalloc(target.bytes);
    memcpy(ref_mem, target.before, target.bytes);
    ref_render(&target.img, display, scale, &layers[3], 1, &dmg, 1, background, ref_mem, NULL);
    status =
        ws_composite(&target.img, display, scale, &layers[3], 1, &region, background, NULL, NULL);
    CHECK(status == WS_OK);
    CHECK(memcmp(target.mem, ref_mem, target.bytes) == 0);
    free(ref_mem);

    mem_image_destroy(&target);
    mem_image_destroy(&top_img);
    mem_image_destroy(&mid_img);
    mem_image_destroy(&bottom_img);
}

static void test_oversized_damage_and_extreme_places(void)
{
    rng_seed(FIXED_SEED ^ 0x4444ULL);
    struct ws_rect display = {-WS_COORD_MAX + 10, WS_COORD_MAX - 8, 10, 8};
    uint32_t scale = 2;
    struct mem_image target;
    mem_image_create(&target, 20, 16, 20 * 4 + 4);
    struct mem_image image;
    mem_image_create(&image, 7, 5, 7 * 4 + 8);
    struct ws_layer layer = {0};
    layer.bounds = display;
    layer.image = image.img;
    layer.alpha = 0.75f;
    layer.opaque = false;
    uint32_t background = 0xff112233u;

    struct ws_rect huge = {-20000000, -20000000, 40000000, 40000000};
    CHECK(!ws_rect_valid(huge));
    check_reference_scene(&target, display, scale, &layer, 1, &huge, 1, background);

    struct ws_layer off = layer;
    off.bounds = (struct ws_rect){WS_COORD_MAX - 2, WS_COORD_MAX - 2, 4, 4};
    check_reference_scene(&target, display, scale, &off, 1, &huge, 1, background);

    mem_image_destroy(&target);
    mem_image_destroy(&image);
}

static void test_uncovered_piece_limit(unsigned stripes)
{
    rng_seed(FIXED_SEED ^ (0x5555ULL + stripes));
    const uint32_t width = 2200;
    const uint32_t height = 2;
    struct ws_rect display = {0, 0, (int32_t)width, (int32_t)height};
    struct mem_image target;
    mem_image_create(&target, width, height, (size_t)width * 4u);

    size_t count = (size_t)stripes + 1u;
    struct ws_layer *layers = (struct ws_layer *)(void *)xmalloc(count * sizeof(*layers));
    memset(layers, 0, count * sizeof(*layers));
    uint32_t *stripe_px = xmalloc((size_t)stripes * 2u * sizeof(uint32_t));
    uint32_t *stripe_before = xmalloc((size_t)stripes * 2u * sizeof(uint32_t));
    for (size_t i = 0; i < (size_t)stripes * 2u; i++)
        stripe_px[i] = (uint32_t)(rng_next() >> 32) | 0xff000000u;
    memcpy(stripe_before, stripe_px, (size_t)stripes * 2u * sizeof(uint32_t));

    for (unsigned i = 0; i < stripes; i++) {
        layers[i].bounds = (struct ws_rect){(int32_t)(2u * i), 0, 1, (int32_t)height};
        layers[i].image.pixels = &stripe_px[(size_t)i * 2u];
        layers[i].image.width = 1;
        layers[i].image.height = 2;
        layers[i].image.row_bytes = 4;
        layers[i].alpha = 1.0f;
        layers[i].opaque = true;
    }
    uint32_t *bottom_px = xmalloc((size_t)width * height * sizeof(uint32_t));
    uint32_t *bottom_before = xmalloc((size_t)width * height * sizeof(uint32_t));
    for (size_t i = 0; i < (size_t)width * height; i++)
        bottom_px[i] = (uint32_t)(rng_next() >> 32) | 0xff000000u;
    memcpy(bottom_before, bottom_px, (size_t)width * height * sizeof(uint32_t));

    size_t last = (size_t)stripes;
    layers[last].bounds = display;
    layers[last].image.pixels = bottom_px;
    layers[last].image.width = width;
    layers[last].image.height = height;
    layers[last].image.row_bytes = (size_t)width * 4u;
    layers[last].alpha = 1.0f;
    layers[last].opaque = true;

    struct ws_rect dmg = display;
    struct ws_region region = {&dmg, 1, 1};
    uint32_t background = 0xff070809u;
    mem_image_restore(&target);
    unsigned char *ref_mem = xmalloc(target.bytes);
    memcpy(ref_mem, target.before, target.bytes);
    ref_render(&target.img, display, 1, layers, count, &dmg, 1, background, ref_mem, NULL);
    struct ws_composite_stats stats = {0, 0};
    enum ws_status status =
        ws_composite(&target.img, display, 1, layers, count, &region, background, &stats, NULL);
    CHECK(status == WS_OK);
    CHECK(memcmp(target.mem, ref_mem, target.bytes) == 0);

    // Also past the limit of pieces, where the sweep draws.
    CHECK(stats.pixels_written == (uint64_t)width * height);
    CHECK(stats.pixels_blended == 0);
    CHECK(memcmp(stripe_px, stripe_before, (size_t)stripes * 2u * sizeof(uint32_t)) == 0);
    CHECK(memcmp(bottom_px, bottom_before, (size_t)width * height * sizeof(uint32_t)) == 0);

    free(ref_mem);
    free(stripe_before);
    free(stripe_px);
    free(bottom_before);
    free(bottom_px);
    free(layers);
    mem_image_destroy(&target);
}

static void test_failed_allocation(int sweep)
{
    ws_composite_force_sweep(sweep);
    rng_seed(FIXED_SEED ^ 0x6666ULL);
    struct random_scene sc;
    random_scene_build(&sc);
    // Ensure at least two damage rectangles so region growth and plan growth allocate.
    sc.damage_rects[0] =
        (struct ws_rect){sc.display.x, sc.display.y, sc.display.width, sc.display.height};
    sc.damage_rects[1] = (struct ws_rect){sc.display.x - 1, sc.display.y - 1, 1, 1};
    sc.damage.rects = sc.damage_rects;
    sc.damage.count = 2;
    sc.damage.capacity = 2;
    if (sc.layer_count == 0) {
        mem_image_create(&sc.images[0], 4, 4, 16);
        sc.layers[0].bounds = sc.display;
        sc.layers[0].image = sc.images[0].img;
        sc.layers[0].alpha = 0.5f;
        sc.layers[0].opaque = false;
        sc.layer_count = 1;
    }

    unsigned char *ref_mem = xmalloc(sc.target.bytes);
    memcpy(ref_mem, sc.target.before, sc.target.bytes);
    ref_render(&sc.target.img, sc.display, sc.scale, sc.layers, sc.layer_count, sc.damage.rects,
               sc.damage.count, sc.background, ref_mem, NULL);

    const unsigned long attempts = 64u;
    bool saw_no_memory = false;
    for (unsigned long i = 1u; i <= attempts; i++) {
        mem_image_restore(&sc.target);
        alloc_calls = 0;
        alloc_fail_at = i;
        struct ws_composite_stats stats = {0, 0};
        enum ws_status status =
            ws_composite(&sc.target.img, sc.display, sc.scale, sc.layers, sc.layer_count,
                         &sc.damage, sc.background, &stats, NULL);
        alloc_fail_at = 0;
        CHECK(status == WS_OK || status == WS_ERR_NO_MEMORY);
        if (status == WS_ERR_NO_MEMORY) {
            saw_no_memory = true;
            CHECK(memcmp(sc.target.mem, sc.target.before, sc.target.bytes) == 0);
        }
        else {
            CHECK(memcmp(sc.target.mem, ref_mem, sc.target.bytes) == 0);
        }
    }
    CHECK(saw_no_memory);
    alloc_fail_at = 0;
    alloc_calls = 0;
    ws_composite_force_sweep(0);
    free(ref_mem);
    random_scene_free(&sc);
}

// ws_cover.h against a grid of cells, each asked for by itself.
static void test_cover(void)
{
    enum { SIDE = 24, LAYERS = 20 };
    rng_seed(FIXED_SEED ^ 0x7777ULL);
    size_t wrong = 0;
    for (int round = 0; round < 400; round++) {
        struct ws_region area = {0};
        for (uint64_t n = rng_next() % 6; n > 0; n--) {
            struct ws_rect r = {(int32_t)(rng_next() % SIDE), (int32_t)(rng_next() % SIDE),
                                (int32_t)(rng_next() % 9), (int32_t)(rng_next() % 9)};
            CHECK(ws_region_add(&area, r) == WS_OK);
        }
        struct ws_cover_layer layers[LAYERS];
        size_t count = (size_t)(rng_next() % (LAYERS + 1));
        for (size_t i = 0; i < count; i++) {
            layers[i].bounds =
                (struct ws_rect){(int32_t)(rng_next() % 30) - 5, (int32_t)(rng_next() % 30) - 5,
                                 (int32_t)(rng_next() % 20), (int32_t)(rng_next() % 20)};
            layers[i].covers = rng_next() % 2 == 0;
        }
        uint32_t rows_max = (uint32_t)(rng_next() % 5);
        struct ws_cover cover;
        CHECK(ws_cover_start(&cover, area.rects, area.count, layers, count, rows_max) == WS_OK);
        int32_t row = -1; // the last one given
        uint64_t cells = 0;
        while (ws_cover_next(&cover)) {
            wrong += cover.top <= row || cover.bottom <= cover.top || cover.column_count == 0 ||
                     (uint32_t)(cover.bottom - cover.top) > (rows_max == 0 ? 1 : rows_max);
            row = cover.bottom - 1;
            for (size_t k = 0; k < cover.column_count; k++)
                wrong += cover.columns[k].left >= cover.columns[k].right ||
                         (k > 0 && cover.columns[k].left <= cover.columns[k - 1].right);
            for (int32_t y = cover.top; y < cover.bottom; y++) {
                for (int32_t x = -5; x < SIDE + 10; x++) {
                    bool inside = false;
                    for (size_t k = 0; k < cover.column_count; k++)
                        inside =
                            inside || (x >= cover.columns[k].left && x < cover.columns[k].right);
                    wrong += inside != ws_region_contains(&area, x, y);
                    // The covering layer that is seen here, and the spans that say so.
                    size_t seen = 0;
                    while (seen < count &&
                           !(layers[seen].covers && ws_rect_contains(layers[seen].bounds, x, y)))
                        seen++;
                    size_t given = 0;
                    size_t before = 0;
                    for (size_t s = 0; s < cover.span_count; s++) {
                        const struct ws_cover_span *span = &cover.spans[s];
                        bool here = x >= span->left && x < span->right;
                        bool covers = span->layer == WS_COVER_NOTHING || layers[span->layer].covers;
                        wrong += s > 0 && span->layer < cover.spans[s - 1].layer;
                        given += here && covers;
                        wrong += here && covers &&
                                 span->layer != (seen == count ? WS_COVER_NOTHING : seen);
                        before += here && !covers && span->layer < seen;
                    }
                    wrong += given != (inside ? 1 : 0);
                    size_t glass = 0;
                    for (size_t i = 0; i < seen; i++)
                        glass += ws_rect_contains(layers[i].bounds, x, y);
                    wrong += inside && before != glass;
                    cells += inside;
                }
            }
        }
        CHECK(cells == ws_region_area(&area));
        ws_cover_end(&cover);
        ws_region_free(&area);
    }
    CHECK(wrong == 0);
}

static unsigned long pauses;

static void count_pause(void *context)
{
    CHECK(context == &pauses);
    pauses++;
}

// Windows that cut the picture into more than a thousand pieces in front of hundreds that are
// opaque, all but as large as the display, and none of which covers it: every pixel is still stored
// once. And a caller with something else to do is asked again and again, whoever draws.
static void test_many_opaque(void)
{
    enum { WIDTH = 1200, HEIGHT = 900, LINES = 34, BEHIND = 600, COUNT = 2 * LINES + BEHIND };
    const struct ws_rect display = {0, 0, WIDTH, HEIGHT};
    struct mem_image target;
    mem_image_create(&target, WIDTH, HEIGHT, WIDTH * 4);
    static struct ws_layer layers[COUNT];
    static uint32_t colours[COUNT];
    for (int i = 0; i < COUNT; i++) {
        colours[i] = 0xFF000000u | (uint32_t)i * 0x3579Bu;
        layers[i] = (struct ws_layer){.image = {&colours[i], 1, 1, 4}, .alpha = 1, .opaque = true};
        if (i < LINES)
            layers[i].bounds = (struct ws_rect){i * 35 + 5, 0, 1, HEIGHT};
        else if (i < 2 * LINES)
            layers[i].bounds = (struct ws_rect){0, (i - LINES) * 26 + 5, WIDTH, 1};
        else
            layers[i].bounds = (struct ws_rect){i % 7, i % 5, WIDTH - 7, HEIGHT - 5};
    }
    struct ws_rect all = display;
    const struct ws_region damage = {&all, 1, 1};
    const struct ws_composite_pause pause = {count_pause, &pauses};
    struct ws_composite_stats stats;
    pauses = 0;
    CHECK(ws_composite(&target.img, display, 1, layers, COUNT, &damage, 0xFF102030u, &stats,
                       &pause) == WS_OK);
    CHECK(stats.pixels_written == WIDTH * HEIGHT && stats.pixels_blended == 0);
    CHECK(pauses > 0);
    size_t wrong = 0;
    for (int y = 0; y < HEIGHT; y++) {
        for (int x = 0; x < WIDTH; x++) {
            int k = 0;
            while (k < COUNT && !ws_rect_contains(layers[k].bounds, x, y))
                k++;
            wrong +=
                image_row(&target.img, (uint32_t)y)[x] != (k == COUNT ? 0xFF102030u : colours[k]);
        }
    }
    CHECK(wrong == 0);
    // Seen through, and few enough to be drawn as pieces.
    for (int i = 0; i < 20; i++) {
        layers[i].bounds = display;
        layers[i].alpha = 0.5f;
    }
    pauses = 0;
    CHECK(ws_composite(&target.img, display, 1, layers, 20, &damage, 0, &stats, &pause) == WS_OK);
    CHECK(stats.pixels_blended == 20ull * WIDTH * HEIGHT);
    CHECK(pauses >= 60 && pauses <= 100); // for stretched pixels it counts the time they take
    mem_image_destroy(&target);
}

// See-through layers never cut the uncovered region down, so without a limit each of them is split
// by every uncovered piece made before it. Past the limit the sweep draws: a span for each layer in
// each row at most, and no pixel more than the see-through layers have.
static void test_scattered_pieces(void)
{
    rng_seed(FIXED_SEED ^ 0x7777ULL);
    {
        const uint32_t width = 64, height = 48;
        struct ws_rect display = {0, 0, (int32_t)width, (int32_t)height};
        enum { OPAQUE = 33, COLUMNS = 64 };
        struct mem_image target;
        mem_image_create(&target, width, height, (size_t)width * 4u);
        struct ws_layer layers[OPAQUE + COLUMNS];
        memset(layers, 0, sizeof(layers));
        uint32_t opaque_px[OPAQUE];
        for (int i = 0; i < OPAQUE; i++) {
            opaque_px[i] = (uint32_t)(rng_next() >> 32) | 0xff000000u;
            layers[i].bounds = (struct ws_rect){2 + (i % 11) * 5, 2 + (i / 11) * 13, 1, 1};
            layers[i].image.pixels = &opaque_px[i];
            layers[i].image.width = 1;
            layers[i].image.height = 1;
            layers[i].image.row_bytes = 4;
            layers[i].alpha = 1.0f;
            layers[i].opaque = true;
        }
        uint32_t column_px[48];
        for (uint32_t y = 0; y < height; y++)
            column_px[y] = (uint32_t)(rng_next() >> 32) | 0x80000000u;
        for (int i = 0; i < COLUMNS; i++) {
            struct ws_layer *layer = &layers[OPAQUE + i];
            layer->bounds = (struct ws_rect){i, 0, 1, (int32_t)height};
            layer->image.pixels = column_px;
            layer->image.width = 1;
            layer->image.height = height;
            layer->image.row_bytes = 4;
            layer->alpha = 0.5f;
            layer->opaque = false;
        }
        struct ws_rect dmg = display;
        struct ws_region region = {&dmg, 1, 1};
        uint32_t background = 0xff070809u;
        mem_image_restore(&target);
        unsigned char *ref_mem = xmalloc(target.bytes);
        memcpy(ref_mem, target.before, target.bytes);
        ref_render(&target.img, display, 1, layers, OPAQUE + COLUMNS, &dmg, 1, background, ref_mem,
                   NULL);
        lib_work = 0;
        struct ws_composite_stats stats = {0, 0};
        enum ws_status status = ws_composite(&target.img, display, 1, layers, OPAQUE + COLUMNS,
                                             &region, background, &stats, NULL);
        CHECK(status == WS_OK);
        CHECK(memcmp(target.mem, ref_mem, target.bytes) == 0);
        CHECK(lib_work <= (unsigned long long)(OPAQUE + COLUMNS + (int)width) * height + 4096);
        CHECK(stats.pixels_written <= (uint64_t)width * height + COLUMNS * height);
        free(ref_mem);
        mem_image_destroy(&target);
    }
    {
        const uint32_t width = 400, height = 300;
        struct ws_rect display = {0, 0, (int32_t)width, (int32_t)height};
        enum { OPAQUE = 330, COLUMNS = 3766 };
        size_t count = (size_t)OPAQUE + (size_t)COLUMNS;
        struct mem_image target;
        mem_image_create(&target, width, height, (size_t)width * 4u);
        struct ws_layer *layers = (struct ws_layer *)(void *)xmalloc(count * sizeof(*layers));
        memset(layers, 0, count * sizeof(*layers));
        uint32_t *opaque_px = xmalloc((size_t)OPAQUE * sizeof(uint32_t));
        for (int i = 0; i < OPAQUE; i++) {
            opaque_px[i] = (uint32_t)(rng_next() >> 32) | 0xff000000u;
            layers[i].bounds = (struct ws_rect){2 + (i % 33) * 12, 2 + (i / 33) * 12, 1, 1};
            layers[i].image.pixels = &opaque_px[i];
            layers[i].image.width = 1;
            layers[i].image.height = 1;
            layers[i].image.row_bytes = 4;
            layers[i].alpha = 1.0f;
            layers[i].opaque = true;
        }
        uint32_t *column_px = xmalloc((size_t)height * sizeof(uint32_t));
        for (uint32_t y = 0; y < height; y++)
            column_px[y] = (uint32_t)(rng_next() >> 32) | 0x80000000u;
        for (int i = 0; i < COLUMNS; i++) {
            struct ws_layer *layer = &layers[OPAQUE + i];
            layer->bounds = (struct ws_rect){i % (int)width, 0, 1, (int32_t)height};
            layer->image.pixels = column_px;
            layer->image.width = 1;
            layer->image.height = height;
            layer->image.row_bytes = 4;
            layer->alpha = 0.5f;
            layer->opaque = false;
        }
        struct ws_rect dmg = display;
        struct ws_region region = {&dmg, 1, 1};
        mem_image_restore(&target);
        lib_work = 0;
        struct ws_composite_stats stats = {0, 0};
        enum ws_status status = ws_composite(&target.img, display, 1, layers, count, &region,
                                             0xff070809u, &stats, NULL);
        CHECK(status == WS_OK);
        CHECK(stats.pixels_blended > 0);
        CHECK(lib_work <= (unsigned long long)(count + width) * height + 4096);
        CHECK(stats.pixels_written <= (uint64_t)width * height + COLUMNS * height);
        free(column_px);
        free(opaque_px);
        free(layers);
        mem_image_destroy(&target);
    }
}
#endif

#ifdef WS_LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint64_t seed = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < size; i++) {
        seed ^= data[i];
        seed *= 0x100000001b3ULL;
    }
    rng_seed(seed ^ ((uint64_t)size << 32));
    run_random_scene();
    return 0;
}
#elif defined(WS_FUZZ_STANDALONE)
int main(void);

int main(void)
{
    struct timespec start;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    uint64_t iter = 0;
    for (;;) {
        rng_seed(FIXED_SEED ^ (iter * 0x9e3779b97f4a7c15ULL));
        run_random_scene();
        iter++;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double elapsed =
            (double)(now.tv_sec - start.tv_sec) + (double)(now.tv_nsec - start.tv_nsec) / 1e9;
        if (elapsed >= 2.0)
            break;
    }
    return 0;
}
#else
int main(void);

int main(void)
{
    test_invalid_arguments();
    test_empty_and_offscreen_damage();
    test_hidden_layers_and_null_stats();
    test_oversized_damage_and_extreme_places();
    test_uncovered_piece_limit(1024u);
    test_uncovered_piece_limit(1025u);
    test_scattered_pieces();
    test_failed_allocation(0);
    test_failed_allocation(1);
    test_many_opaque();
    test_cover();
    for (uint32_t i = 0; i < RANDOM_SCENES; i++) {
        rng_seed(FIXED_SEED + (uint64_t)i * 0x100000001b3ULL);
        run_random_scene();
    }
    printf("skylight_composite: plain pixels identical on %lu random scenes\n", plain_scenes);
    printf("skylight_composite: %lu checks, 0 failed\n", checks);
    return 0;
}
#endif
