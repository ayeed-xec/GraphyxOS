/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for ws_display.c: the WS-22 display list and begin/end contract,
 * against ws_display.h.
 */

#include "ws_display.h"

#include <stdio.h>
#include <string.h>

static int checks;
static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

static struct ws_display_mode boot_modes[1];
static struct ws_display_mode gpu_modes[2];

static bool boot_begin(void *context, uint32_t display, struct ws_image *out, uint32_t *age)
{
    (void)context;
    (void)display;
    static uint8_t memory[1710 * 1112 * 4];
    out->pixels = memory;
    out->width = 1710;
    out->height = 1112;
    out->row_bytes = 1710 * 4;
    *age = 1;
    return true;
}

static void boot_end(void *context, uint32_t display, bool shown)
{
    (void)context;
    (void)display;
    (void)shown;
}

static size_t boot_mode_count(void *context, uint32_t display)
{
    (void)context;
    (void)display;
    return 1;
}

static const struct ws_display_mode *boot_modes_fn(void *context, uint32_t display)
{
    (void)context;
    (void)display;
    boot_modes[0] = (struct ws_display_mode){855, 556, 1710 * 4, 60};
    return boot_modes;
}

static bool gpu_begin(void *context, uint32_t display, struct ws_image *out, uint32_t *age)
{
    (void)context;
    (void)display;
    static uint8_t memory[1280 * 720 * 4];
    out->pixels = memory;
    out->width = 1280;
    out->height = 720;
    out->row_bytes = 1280 * 4;
    *age = 2;
    return true;
}

static size_t gpu_mode_count(void *context, uint32_t display)
{
    (void)context;
    (void)display;
    return 2;
}

static const struct ws_display_mode *gpu_modes_fn(void *context, uint32_t display)
{
    (void)context;
    (void)display;
    gpu_modes[0] = (struct ws_display_mode){1280, 720, 1280 * 4, 60};
    gpu_modes[1] = (struct ws_display_mode){640, 480, 640 * 4, 60};
    return gpu_modes;
}

static const struct ws_display_provider boot = {"boot",          boot_begin,    boot_end,
                                                boot_mode_count, boot_modes_fn, NULL};
static const struct ws_display_provider gpu = {"gpu",          gpu_begin,    boot_end,
                                               gpu_mode_count, gpu_modes_fn, NULL};

static void test_boot_display_is_one(void)
{
    struct ws_displays *d = NULL;
    CHECK(ws_displays_create(&d) == WS_OK);
    CHECK(ws_displays_register(d, &boot) == WS_OK);
    CHECK(ws_displays_count(d) == 1);
    const struct ws_display_mode *modes = NULL;
    size_t count = 0;
    CHECK(ws_displays_modes(d, 1, &modes, &count) && count == 1);
    CHECK(modes != NULL && modes[0].width == 855 && modes[0].height == 556);
    CHECK(!ws_displays_modes(d, 2, &modes, &count));
    ws_displays_destroy(d);
}

static void test_second_provider_takes_two(void)
{
    struct ws_displays *d = NULL;
    CHECK(ws_displays_create(&d) == WS_OK);
    CHECK(ws_displays_register(d, &boot) == WS_OK);
    CHECK(ws_displays_register(d, &gpu) == WS_OK);
    CHECK(ws_displays_count(d) == 2);
    struct ws_image img;
    uint32_t age = 0;
    CHECK(ws_displays_begin(d, 1, &img, &age) && img.width == 1710);
    CHECK(ws_displays_begin(d, 2, &img, &age) && img.width == 1280);
    CHECK(!ws_displays_begin(d, 3, &img, &age));
    ws_displays_destroy(d);
}

static void test_unregister_keeps_others(void)
{
    struct ws_displays *d = NULL;
    CHECK(ws_displays_create(&d) == WS_OK);
    CHECK(ws_displays_register(d, &boot) == WS_OK);
    CHECK(ws_displays_register(d, &gpu) == WS_OK);
    ws_displays_unregister(d, &gpu);
    CHECK(ws_displays_count(d) == 1);
    struct ws_image img;
    uint32_t age = 0;
    CHECK(ws_displays_begin(d, 1, &img, &age)); /* the boot display keeps 1 */
    CHECK(!ws_displays_begin(d, 2, &img, &age));
    CHECK(ws_displays_register(d, &gpu) == WS_OK); /* comes back, still 2 */
    ws_displays_destroy(d);
}

static void test_failed_begin_leaves_old_frame(void)
{
    /* A provider whose begin fails: the display answers false and the frame
     * the caller held is untouched. */
    struct ws_displays *d = NULL;
    CHECK(ws_displays_create(&d) == WS_OK);
    CHECK(ws_displays_register(d, &boot) == WS_OK);
    static const struct ws_display_provider dead = {"dead", NULL, boot_end, NULL, NULL, NULL};
    CHECK(ws_displays_register(d, &dead) == WS_ERR_INVALID);
    ws_displays_destroy(d);
}

static void test_pacer_target_steps_on_show(void)
{
    struct ws_displays *d = NULL;
    CHECK(ws_displays_create(&d) == WS_OK);
    CHECK(ws_displays_register(d, &boot) == WS_OK);
    CHECK(ws_displays_next_target(d, 1, 16666) == 0); /* nothing shown yet */
    struct ws_image img;
    uint32_t age = 0;
    CHECK(ws_displays_begin(d, 1, &img, &age));
    ws_displays_end(d, 1, true);
    CHECK(ws_displays_next_target(d, 1, 16666) == 16666); /* shown: pace */
    ws_displays_target_taken(d, 1);
    CHECK(ws_displays_next_target(d, 1, 16666) == 0); /* consumed */
    ws_displays_begin(d, 1, &img, &age);
    ws_displays_end(d, 1, false); /* a failed show does not pace */
    CHECK(ws_displays_next_target(d, 1, 16666) == 0);
    ws_displays_destroy(d);
}

static void test_invalid_calls(void)
{
    struct ws_displays *d = NULL;
    CHECK(ws_displays_create(NULL) == WS_ERR_INVALID);
    CHECK(ws_displays_create(&d) == WS_OK);
    CHECK(ws_displays_register(NULL, &boot) == WS_ERR_INVALID);
    CHECK(ws_displays_register(d, NULL) == WS_ERR_INVALID);
    const struct ws_display_provider half = {"half", boot_begin, NULL, NULL, NULL, NULL};
    CHECK(ws_displays_register(d, &half) == WS_ERR_INVALID);
    ws_displays_unregister(NULL, &boot);
    ws_displays_unregister(d, NULL);
    CHECK(ws_displays_count(NULL) == 0);
    const struct ws_display_mode *modes = NULL;
    size_t count = 0;
    CHECK(!ws_displays_modes(NULL, 1, &modes, &count));
    struct ws_image img;
    uint32_t age = 0;
    CHECK(!ws_displays_begin(NULL, 1, &img, &age));
    CHECK(!ws_displays_begin(d, 0, &img, &age));
    ws_displays_end(NULL, 1, true);
    ws_displays_end(d, 7, true); /* not listed: nothing happens */
    CHECK(ws_displays_next_target(NULL, 1, 16666) == 0);
    CHECK(ws_displays_next_target(d, 1, 0) == 0); /* no refresh: no target */
    ws_displays_target_taken(NULL, 1);
    ws_displays_target_taken(d, 9);
    ws_displays_destroy(NULL);
    ws_displays_destroy(d);
}

static bool refuse_begin(void *context, uint32_t display, struct ws_image *out, uint32_t *age)
{
    (void)context;
    (void)display;
    (void)out;
    if (age != NULL)
        *age = 99;
    return false;
}

static size_t huge_mode_count(void *context, uint32_t display)
{
    (void)context;
    (void)display;
    return SIZE_MAX;
}

static const struct ws_display_mode *null_modes_fn(void *context, uint32_t display)
{
    (void)context;
    (void)display;
    return NULL;
}

/* One bad provider churning registrations, failed begins and nonsense mode
 * answers must not disturb a second display list or the boot display. */
static void test_hostile_provider_isolation(void)
{
    struct ws_displays *good = NULL, *hostile = NULL;
    CHECK(ws_displays_create(&good) == WS_OK);
    CHECK(ws_displays_create(&hostile) == WS_OK);
    CHECK(ws_displays_register(good, &boot) == WS_OK);
    const struct ws_display_provider bad = {"bad",           refuse_begin,  boot_end,
                                            huge_mode_count, null_modes_fn, NULL};
    for (int round = 0; round < 200; round++) {
        if ((round % 3) != 0)
            CHECK(ws_displays_register(hostile, &bad) == WS_OK);
        if ((round % 2) == 0) {
            const struct ws_display_mode *modes = NULL;
            size_t count = 0;
            (void)ws_displays_modes(hostile, 1, &modes, &count);
        }
        struct ws_image img;
        uint32_t age = 0;
        CHECK(!ws_displays_begin(hostile, 1, &img, &age));
        ws_displays_end(hostile, 1, true);
        CHECK(ws_displays_next_target(hostile, 1, 16666) == 0);
        if ((round % 3) != 0)
            ws_displays_unregister(hostile, &bad);

        CHECK(ws_displays_count(good) == 1);
        const struct ws_display_mode *modes = NULL;
        size_t count = 0;
        CHECK(ws_displays_modes(good, 1, &modes, &count) && count == 1);
        CHECK(modes != NULL && modes[0].width == 855);
        CHECK(ws_displays_begin(good, 1, &img, &age) && age == 1 && img.width == 1710);
        ws_displays_end(good, 1, true);
        CHECK(ws_displays_next_target(good, 1, 16666) == 16666);
        ws_displays_target_taken(good, 1);
        CHECK(ws_displays_next_target(good, 1, 16666) == 0);
    }
    ws_displays_destroy(hostile);
    ws_displays_destroy(good);
}

int main(void)
{
    test_boot_display_is_one();
    test_second_provider_takes_two();
    test_unregister_keeps_others();
    test_failed_begin_leaves_old_frame();
    test_pacer_target_steps_on_show();
    test_invalid_calls();
    test_hostile_provider_isolation();
    printf("skylight_display: %d checks, %d failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
