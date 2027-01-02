/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for ws_hid.c: boot keyboard and boot mouse reports turned into
 * router inputs. Expected values come from ws_hid.h, the window server spec
 * and the public HID 1.11 and Events.h tables, never from what ws_hid.c prints.
 */

#include "ws_hid.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static unsigned long checks;
static unsigned long failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

#define NS_PER_MS UINT64_C(1000000)

// The one device of the tests that have one.
static struct ws_keyboard_device keys_of;
static struct ws_mouse_device buttons_of;

static void keyboard_init(struct ws_keyboard *keyboard, uint64_t delay, uint64_t between)
{
    ws_keyboard_init(keyboard, delay, between);
    memset(&keys_of, 0, sizeof keys_of);
}

static struct ws_mouse mouse_at(double x, double y)
{
    memset(&buttons_of, 0, sizeof buttons_of);
    return (struct ws_mouse){.x = x, .y = y};
}

static void make_report(uint8_t report[8], uint8_t modifiers, const uint8_t *keys, size_t count)
{
    memset(report, 0, 8);
    report[0] = modifiers;
    for (size_t i = 0; i < count && i < 6; i++)
        report[2 + i] = keys[i];
}

static void make_mouse(uint8_t report[4], uint8_t buttons, int dx, int dy, int wheel)
{
    report[0] = buttons;
    report[1] = (uint8_t)(int8_t)dx;
    report[2] = (uint8_t)(int8_t)dy;
    report[3] = (uint8_t)(int8_t)wheel;
}

static bool point_on(const struct ws_rect *displays, size_t count, double x, double y)
{
    for (size_t i = 0; i < count; i++) {
        if (ws_rect_contains(displays[i], x, y))
            return true;
    }
    return false;
}

static void test_key_codes(void)
{
    static const struct {
        uint8_t usage;
        int32_t code;
    } map[] = {
        {0x04, 0x00}, {0x05, 0x0B}, {0x06, 0x08}, {0x07, 0x02}, {0x08, 0x0E}, {0x09, 0x03},
        {0x0A, 0x05}, {0x0B, 0x04}, {0x0C, 0x22}, {0x0D, 0x26}, {0x0E, 0x28}, {0x0F, 0x25},
        {0x10, 0x2E}, {0x11, 0x2D}, {0x12, 0x1F}, {0x13, 0x23}, {0x14, 0x0C}, {0x15, 0x0F},
        {0x16, 0x01}, {0x17, 0x11}, {0x18, 0x20}, {0x19, 0x09}, {0x1A, 0x0D}, {0x1B, 0x07},
        {0x1C, 0x10}, {0x1D, 0x06}, {0x1E, 0x12}, {0x1F, 0x13}, {0x20, 0x14}, {0x21, 0x15},
        {0x22, 0x17}, {0x23, 0x16}, {0x24, 0x1A}, {0x25, 0x1C}, {0x26, 0x19}, {0x27, 0x1D},
        {0x28, 0x24}, {0x29, 0x35}, {0x2A, 0x33}, {0x2B, 0x30}, {0x2C, 0x31}, {0x2D, 0x1B},
        {0x2E, 0x18}, {0x2F, 0x21}, {0x30, 0x1E}, {0x31, 0x2A}, {0x33, 0x29}, {0x34, 0x27},
        {0x35, 0x32}, {0x36, 0x2B}, {0x37, 0x2F}, {0x38, 0x2C}, {0x39, 0x39}, {0x3A, 0x7A},
        {0x3B, 0x78}, {0x3C, 0x63}, {0x3D, 0x76}, {0x3E, 0x60}, {0x3F, 0x61}, {0x40, 0x62},
        {0x41, 0x64}, {0x42, 0x65}, {0x43, 0x6D}, {0x44, 0x67}, {0x45, 0x6F}, {0x4A, 0x73},
        {0x4B, 0x74}, {0x4C, 0x75}, {0x4D, 0x77}, {0x4E, 0x79}, {0x4F, 0x7C}, {0x50, 0x7B},
        {0x51, 0x7D}, {0x52, 0x7E}, {0x53, 0x47}, {0x54, 0x4B}, {0x55, 0x43}, {0x56, 0x4E},
        {0x57, 0x45}, {0x58, 0x4C}, {0x59, 0x53}, {0x5A, 0x54}, {0x5B, 0x55}, {0x5C, 0x56},
        {0x5D, 0x57}, {0x5E, 0x58}, {0x5F, 0x59}, {0x60, 0x5B}, {0x61, 0x5C}, {0x62, 0x52},
        {0x63, 0x41}, {0x67, 0x51}, {0x68, 0x69}, {0x69, 0x6B}, {0x6A, 0x71}, {0x6B, 0x6A},
        {0x6C, 0x40}, {0x6D, 0x4F}, {0x6E, 0x50}, {0x6F, 0x5A}, {0x75, 0x72}, {0xE0, 0x3B},
        {0xE1, 0x38}, {0xE2, 0x3A}, {0xE3, 0x37}, {0xE4, 0x3E}, {0xE5, 0x3C}, {0xE6, 0x3D},
        {0xE7, 0x36},
    };
    static const uint8_t unknown[] = {
        0x00, 0x01, 0x02, 0x03, 0x32, 0x46, 0x47, 0x48, 0x49,
        0x64, 0x65, 0x66, 0x70, 0x74, 0x84, 0x86, 0xE8, 0xFF,
    };

    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        CHECK(ws_key_code(map[i].usage) == map[i].code);
    for (size_t i = 0; i < sizeof unknown / sizeof unknown[0]; i++)
        CHECK(ws_key_code(unknown[i]) == -1);
}

static void test_claim_45_sequences(void)
{
    struct ws_keyboard kb;
    struct ws_input in[WS_HID_INPUTS_MAX];
    uint8_t report[8];
    uint8_t keys[6] = {0};
    uint64_t t = UINT64_C(1000000000);
    size_t n;

    keyboard_init(&kb, 0, 0);
    CHECK(kb.repeat_delay_ns == UINT64_C(500000000));
    CHECK(kb.repeat_ns == UINT64_C(84000000));
    CHECK(ws_keyboard_modifiers(&kb) == 0);
    CHECK(ws_keyboard_wake_time(&kb) == 0);

    make_report(report, 0x02, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 0x38 && in[0].down == 1 &&
          in[0].modifiers == WS_MOD_SHIFT && in[0].time_ns == t);
    CHECK(ws_keyboard_modifiers(&kb) == WS_MOD_SHIFT);

    keys[0] = 0x05;
    make_report(report, 0x02, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t + NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x0B && in[0].down == 1 &&
          in[0].repeat == 0 && in[0].modifiers == WS_MOD_SHIFT);
    CHECK(ws_keyboard_wake_time(&kb) == t + NS_PER_MS + UINT64_C(500000000));

    make_report(report, 0x02, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t + 2 * NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x0B && in[0].down == 0 &&
          in[0].modifiers == WS_MOD_SHIFT);

    make_report(report, 0x00, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t + 3 * NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 0x38 && in[0].down == 0 &&
          in[0].modifiers == 0);
    CHECK(ws_keyboard_modifiers(&kb) == 0);
    CHECK(ws_keyboard_wake_time(&kb) == 0);

    keyboard_init(&kb, 0, 0);
    uint16_t types[4] = {0};
    uint32_t last_modifiers = 0;

    make_report(report, 0x02, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t, in);
    CHECK(n == 1 && in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 0x38 && in[0].down == 1 &&
          in[0].modifiers == WS_MOD_SHIFT);
    types[0] = n == 1 ? in[0].type : 0;

    keys[0] = 0x05;
    make_report(report, 0x02, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t + NS_PER_MS, in);
    CHECK(n == 1 && in[0].type == WS_INPUT_KEY && in[0].key_code == 0x0B && in[0].down == 1 &&
          in[0].modifiers == WS_MOD_SHIFT);
    types[1] = n == 1 ? in[0].type : 0;

    make_report(report, 0x00, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t + 2 * NS_PER_MS, in);
    CHECK(n == 1 && in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 0x38 && in[0].down == 0 &&
          in[0].modifiers == 0);
    types[2] = n == 1 ? in[0].type : 0;
    CHECK(ws_keyboard_modifiers(&kb) == 0);

    make_report(report, 0x00, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t + 3 * NS_PER_MS, in);
    CHECK(n == 1 && in[0].type == WS_INPUT_KEY && in[0].key_code == 0x0B && in[0].down == 0 &&
          in[0].modifiers == 0);
    last_modifiers = n == 1 ? in[0].modifiers : 1u;
    types[3] = n == 1 ? in[0].type : 0;

    CHECK(types[0] == WS_INPUT_MODIFIERS && types[1] == WS_INPUT_KEY &&
          types[2] == WS_INPUT_MODIFIERS && types[3] == WS_INPUT_KEY);
    CHECK(last_modifiers == 0);
}

static void test_twenty_inputs(void)
{
    struct ws_keyboard kb;
    struct ws_input in[WS_HID_INPUTS_MAX];
    uint8_t report[8];
    static const uint8_t old_keys[6] = {0x04, 0x05, 0x06, 0x07, 0x08, 0x09};
    static const uint8_t new_keys[6] = {0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F};
    static const uint16_t old_codes[6] = {0x00, 0x0B, 0x08, 0x02, 0x0E, 0x03};
    static const uint16_t new_codes[6] = {0x05, 0x04, 0x22, 0x26, 0x28, 0x25};
    static const uint16_t mod_codes[8] = {0x3B, 0x38, 0x3A, 0x37, 0x3E, 0x3C, 0x3D, 0x36};
    static const uint32_t mod_states[8] = {
        WS_MOD_CONTROL,
        WS_MOD_CONTROL | WS_MOD_SHIFT,
        WS_MOD_CONTROL | WS_MOD_SHIFT | WS_MOD_OPTION,
        WS_MOD_CONTROL | WS_MOD_SHIFT | WS_MOD_OPTION | WS_MOD_COMMAND,
        WS_MOD_CONTROL | WS_MOD_SHIFT | WS_MOD_OPTION | WS_MOD_COMMAND,
        WS_MOD_CONTROL | WS_MOD_SHIFT | WS_MOD_OPTION | WS_MOD_COMMAND,
        WS_MOD_CONTROL | WS_MOD_SHIFT | WS_MOD_OPTION | WS_MOD_COMMAND,
        WS_MOD_CONTROL | WS_MOD_SHIFT | WS_MOD_OPTION | WS_MOD_COMMAND,
    };
    uint32_t all = WS_MOD_CONTROL | WS_MOD_SHIFT | WS_MOD_OPTION | WS_MOD_COMMAND;

    keyboard_init(&kb, 0, 0);
    make_report(report, 0x00, old_keys, 6);
    size_t n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(2000000000), in);
    CHECK(n == 6);
    for (size_t i = 0; i < 6; i++) {
        CHECK(in[i].type == WS_INPUT_KEY && in[i].key_code == old_codes[i] && in[i].down == 1 &&
              in[i].modifiers == 0);
    }

    make_report(report, 0xFF, new_keys, 6);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(2000000000) + NS_PER_MS, in);
    CHECK(n == 20);
    for (size_t i = 0; i < 6; i++) {
        CHECK(in[i].type == WS_INPUT_KEY && in[i].down == 0 && in[i].key_code == old_codes[i] &&
              in[i].modifiers == 0);
    }
    for (size_t i = 0; i < 8; i++) {
        CHECK(in[6 + i].type == WS_INPUT_MODIFIERS && in[6 + i].down == 1 &&
              in[6 + i].key_code == mod_codes[i] && in[6 + i].modifiers == mod_states[i]);
    }
    for (size_t i = 0; i < 6; i++) {
        CHECK(in[14 + i].type == WS_INPUT_KEY && in[14 + i].down == 1 &&
              in[14 + i].key_code == new_codes[i] && in[14 + i].modifiers == all);
    }
    CHECK(ws_keyboard_modifiers(&kb) == all);
}

static void test_modifier_pairs(void)
{
    struct ws_keyboard kb;
    struct ws_input in[WS_HID_INPUTS_MAX];
    uint8_t report[8];
    static const struct {
        uint8_t left;
        uint8_t right;
        uint16_t left_code;
        uint16_t right_code;
        uint32_t bit;
    } pairs[] = {
        {0x01, 0x10, 0x3B, 0x3E, WS_MOD_CONTROL},
        {0x02, 0x20, 0x38, 0x3C, WS_MOD_SHIFT},
        {0x04, 0x40, 0x3A, 0x3D, WS_MOD_OPTION},
        {0x08, 0x80, 0x37, 0x36, WS_MOD_COMMAND},
    };

    for (size_t p = 0; p < sizeof pairs / sizeof pairs[0]; p++) {
        keyboard_init(&kb, 0, 0);
        make_report(report, (uint8_t)(pairs[p].left | pairs[p].right), NULL, 0);
        size_t n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(3000000000), in);
        CHECK(n == 2);
        CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].down == 1 &&
              in[0].key_code == pairs[p].left_code && in[0].modifiers == pairs[p].bit);
        CHECK(in[1].type == WS_INPUT_MODIFIERS && in[1].down == 1 &&
              in[1].key_code == pairs[p].right_code && in[1].modifiers == pairs[p].bit);
        CHECK(in[0].key_code != in[1].key_code);
        CHECK(ws_keyboard_modifiers(&kb) == pairs[p].bit);
    }

    keyboard_init(&kb, 0, 0);
    make_report(report, 0x02, NULL, 0);
    size_t n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(3100000000), in);
    CHECK(n == 1 && in[0].key_code == 0x38 && in[0].down == 1 && in[0].modifiers == WS_MOD_SHIFT);

    make_report(report, 0x20, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(3100000000) + NS_PER_MS, in);
    CHECK(n == 2);
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 0x38 && in[0].down == 0 &&
          in[0].modifiers == 0);
    CHECK(in[1].type == WS_INPUT_MODIFIERS && in[1].key_code == 0x3C && in[1].down == 1 &&
          in[1].modifiers == WS_MOD_SHIFT);
    CHECK(ws_keyboard_modifiers(&kb) == WS_MOD_SHIFT);
}

static void test_caps_lock(void)
{
    struct ws_keyboard kb;
    struct ws_input in[WS_HID_INPUTS_MAX];
    uint8_t report[8];
    uint8_t keys[2];

    keyboard_init(&kb, 0, 0);
    keys[0] = 0x39;
    make_report(report, 0x00, keys, 1);
    size_t n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(4000000000), in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 57 && in[0].down == 1 &&
          in[0].modifiers == WS_MOD_CAPS_LOCK);
    CHECK(kb.caps_lock && ws_keyboard_modifiers(&kb) == WS_MOD_CAPS_LOCK);

    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(4000000000) + NS_PER_MS, in);
    CHECK(n == 0);
    CHECK(kb.caps_lock && ws_keyboard_modifiers(&kb) == WS_MOD_CAPS_LOCK);

    make_report(report, 0x00, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(4000000000) + 2 * NS_PER_MS, in);
    CHECK(n == 0);
    CHECK(kb.caps_lock && ws_keyboard_modifiers(&kb) == WS_MOD_CAPS_LOCK);

    keys[0] = 0x05;
    make_report(report, 0x02, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(4000000000) + 3 * NS_PER_MS, in);
    CHECK(n == 2);
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 0x38 && in[0].down == 1 &&
          in[0].modifiers == (WS_MOD_CAPS_LOCK | WS_MOD_SHIFT));
    CHECK(in[1].type == WS_INPUT_KEY && in[1].key_code == 0x0B && in[1].down == 1 &&
          in[1].modifiers == (WS_MOD_CAPS_LOCK | WS_MOD_SHIFT));
    make_report(report, 0x00, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(4000000000) + 4 * NS_PER_MS, in);
    CHECK(n == 2);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x0B && in[0].down == 0 &&
          in[0].modifiers == (WS_MOD_CAPS_LOCK | WS_MOD_SHIFT));
    CHECK(in[1].type == WS_INPUT_MODIFIERS && in[1].key_code == 0x38 && in[1].down == 0 &&
          in[1].modifiers == WS_MOD_CAPS_LOCK);
    CHECK(kb.caps_lock && ws_keyboard_modifiers(&kb) == WS_MOD_CAPS_LOCK);

    keys[0] = 0x39;
    make_report(report, 0x00, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(4000000000) + 5 * NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 57 && in[0].down == 1 &&
          in[0].modifiers == 0);
    CHECK(!kb.caps_lock && ws_keyboard_modifiers(&kb) == 0);

    keyboard_init(&kb, 0, 0);
    keys[0] = 0x39;
    keys[1] = 0x04;
    make_report(report, 0x00, keys, 2);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(4100000000), in);
    CHECK(n == 2);
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 57 && in[0].down == 1 &&
          in[0].modifiers == WS_MOD_CAPS_LOCK);
    CHECK(in[1].type == WS_INPUT_KEY && in[1].key_code == 0x00 && in[1].down == 1 &&
          in[1].modifiers == WS_MOD_CAPS_LOCK);
    make_report(report, 0x00, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(4100000000) + NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x00 && in[0].down == 0 &&
          in[0].modifiers == WS_MOD_CAPS_LOCK);
    CHECK(kb.caps_lock);
}

static void test_ignored_and_duplicates(void)
{
    struct ws_keyboard kb;
    struct ws_input in[WS_HID_INPUTS_MAX];
    uint8_t report[8];
    uint8_t keys[6];

    keyboard_init(&kb, 0, 0);
    keys[0] = 0xE1;
    keys[1] = 0x04;
    make_report(report, 0x02, keys, 2);
    size_t n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(5000000000), in);
    CHECK(n == 2);
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 0x38 && in[0].down == 1);
    CHECK(in[1].type == WS_INPUT_KEY && in[1].key_code == 0x00 && in[1].down == 1);
    make_report(report, 0x00, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(5000000000) + NS_PER_MS, in);
    CHECK(n == 2);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x00 && in[0].down == 0);
    CHECK(in[1].type == WS_INPUT_MODIFIERS && in[1].key_code == 0x38 && in[1].down == 0);

    keyboard_init(&kb, 0, 0);
    keys[0] = 0x00;
    keys[1] = 0x02;
    keys[2] = 0x03;
    keys[3] = 0x46;
    keys[4] = 0xE1;
    keys[5] = 0x04;
    make_report(report, 0x00, keys, 6);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(5100000000), in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x00 && in[0].down == 1);
    make_report(report, 0x00, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(5100000000) + NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x00 && in[0].down == 0);

    keyboard_init(&kb, 0, 0);
    keys[0] = 0x05;
    keys[1] = 0x05;
    keys[2] = 0x0B;
    make_report(report, 0x00, keys, 3);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(5200000000), in);
    CHECK(n == 2);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x0B && in[0].down == 1);
    CHECK(in[1].type == WS_INPUT_KEY && in[1].key_code == 0x04 && in[1].down == 1);
    keys[0] = 0x05;
    make_report(report, 0x00, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(5200000000) + NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x04 && in[0].down == 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(5200000000) + 2 * NS_PER_MS, in);
    CHECK(n == 0);
    make_report(report, 0x00, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(5200000000) + 3 * NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x0B && in[0].down == 0);
}

static void test_invalid_and_short(void)
{
    struct ws_keyboard kb;
    struct ws_input in[WS_HID_INPUTS_MAX];
    uint8_t report[8];
    uint8_t keys[6] = {0};

    keyboard_init(&kb, 0, 0);
    keys[0] = 0x05;
    make_report(report, 0x02, keys, 1);
    (void)ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(6000000000), in);
    struct ws_keyboard before = kb;

    memset(report, 0, sizeof report);
    report[0] = 0xFF;
    report[2] = 0x04;
    report[3] = 0x01;
    report[5] = 0x06;
    size_t n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(6000000000) + NS_PER_MS, in);
    CHECK(n == 0);
    CHECK(memcmp(&kb, &before, sizeof kb) == 0);

    memset(report, 0, sizeof report);
    report[7] = 0x01;
    n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(6000000000) + 2 * NS_PER_MS, in);
    CHECK(n == 0);
    CHECK(memcmp(&kb, &before, sizeof kb) == 0);

    memset(report, 0, sizeof report);
    report[0] = 0xFF;
    report[2] = 0x06;
    for (size_t len = 0; len < 8; len++) {
        n = ws_keyboard_report(&kb, &keys_of, report, len, UINT64_C(6000000000), in);
        CHECK(n == 0);
        CHECK(memcmp(&kb, &before, sizeof kb) == 0);
    }

    keyboard_init(&kb, 0, 0);
    uint8_t longer[9] = {0, 0, 0x05, 0, 0, 0, 0, 0, 0x06};
    n = ws_keyboard_report(&kb, &keys_of, longer, sizeof longer, UINT64_C(6100000000), in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x0B && in[0].down == 1);
}

static void test_key_extras(void)
{
    struct ws_keyboard kb;
    struct ws_input in[WS_HID_INPUTS_MAX];
    uint8_t report[8];
    uint8_t keys[1];
    static const struct {
        uint8_t usage;
        int32_t code;
        uint32_t extra;
    } entries[] = {
        {0x53, 0x47, WS_MOD_KEYPAD},
        {0x58, 0x4C, WS_MOD_KEYPAD},
        {0x59, 0x53, WS_MOD_KEYPAD},
        {0x67, 0x51, WS_MOD_KEYPAD},
        {0x3A, 0x7A, WS_MOD_FUNCTION},
        {0x45, 0x6F, WS_MOD_FUNCTION},
        {0x68, 0x69, WS_MOD_FUNCTION},
        {0x6F, 0x5A, WS_MOD_FUNCTION},
        {0x4A, 0x73, WS_MOD_FUNCTION},
        {0x4B, 0x74, WS_MOD_FUNCTION},
        {0x4C, 0x75, WS_MOD_FUNCTION},
        {0x4D, 0x77, WS_MOD_FUNCTION},
        {0x4E, 0x79, WS_MOD_FUNCTION},
        {0x4F, 0x7C, WS_MOD_KEYPAD | WS_MOD_FUNCTION},
        {0x50, 0x7B, WS_MOD_KEYPAD | WS_MOD_FUNCTION},
        {0x51, 0x7D, WS_MOD_KEYPAD | WS_MOD_FUNCTION},
        {0x52, 0x7E, WS_MOD_KEYPAD | WS_MOD_FUNCTION},
        {0x75, 0x72, 0},
    };

    for (size_t i = 0; i < sizeof entries / sizeof entries[0]; i++) {
        keyboard_init(&kb, 0, 0);
        keys[0] = entries[i].usage;
        make_report(report, 0x00, keys, 1);
        size_t n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(7000000000), in);
        CHECK(n == 1);
        CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == (uint16_t)entries[i].code &&
              in[0].down == 1 && in[0].modifiers == entries[i].extra);
        CHECK(ws_keyboard_modifiers(&kb) == 0);
        make_report(report, 0x00, NULL, 0);
        n = ws_keyboard_report(&kb, &keys_of, report, 8, UINT64_C(7000000000) + NS_PER_MS, in);
        CHECK(n == 1);
        CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == (uint16_t)entries[i].code &&
              in[0].down == 0 && in[0].modifiers == entries[i].extra);
        CHECK(ws_keyboard_modifiers(&kb) == 0);
    }
}

static void test_repeat(void)
{
    struct ws_keyboard kb;
    struct ws_input in[WS_HID_INPUTS_MAX];
    struct ws_input rep;
    uint8_t report[8];
    uint8_t keys[6];
    uint64_t t = UINT64_C(8000000000);

    keyboard_init(&kb, 0, 0);
    keys[0] = 0x05;
    make_report(report, 0x00, keys, 1);
    size_t n = ws_keyboard_report(&kb, &keys_of, report, 8, t, in);
    CHECK(n == 1 && in[0].type == WS_INPUT_KEY && in[0].down == 1 && in[0].repeat == 0);

    uint64_t due = t + UINT64_C(500000000);
    CHECK(ws_keyboard_wake_time(&kb) == due);
    memset(&rep, 0, sizeof rep);
    CHECK(!ws_keyboard_repeat(&kb, due - 1, &rep));
    CHECK(ws_keyboard_wake_time(&kb) == due);

    CHECK(ws_keyboard_repeat(&kb, due, &rep));
    CHECK(rep.type == WS_INPUT_KEY && rep.key_code == 0x0B && rep.down == 1 && rep.repeat == 1 &&
          rep.modifiers == 0 && rep.time_ns == due);
    CHECK(ws_keyboard_wake_time(&kb) == due + UINT64_C(84000000));

    CHECK(!ws_keyboard_repeat(&kb, due + UINT64_C(84000000) - 1, &rep));
    CHECK(ws_keyboard_repeat(&kb, due + UINT64_C(84000000), &rep));
    CHECK(rep.type == WS_INPUT_KEY && rep.key_code == 0x0B && rep.down == 1 && rep.repeat == 1 &&
          rep.time_ns == due + UINT64_C(84000000));
    CHECK(ws_keyboard_wake_time(&kb) == due + 2 * UINT64_C(84000000));
    CHECK(!ws_keyboard_repeat(&kb, due + 2 * UINT64_C(84000000) - 1, &rep));
    CHECK(ws_keyboard_repeat(&kb, due + 2 * UINT64_C(84000000), &rep));

    uint64_t next_due = ws_keyboard_wake_time(&kb);
    uint64_t late = next_due + UINT64_C(1000000000);
    CHECK(ws_keyboard_repeat(&kb, late, &rep));
    CHECK(rep.time_ns == late && rep.repeat == 1);
    CHECK(ws_keyboard_wake_time(&kb) == late + UINT64_C(84000000));
    CHECK(!ws_keyboard_repeat(&kb, late, &rep));
    CHECK(!ws_keyboard_repeat(&kb, late + UINT64_C(84000000) - 1, &rep));

    keyboard_init(&kb, 1000, 300);
    CHECK(kb.repeat_delay_ns == 1000 && kb.repeat_ns == 300);
    make_report(report, 0x00, keys, 1);
    (void)ws_keyboard_report(&kb, &keys_of, report, 8, t, in);
    CHECK(ws_keyboard_wake_time(&kb) == t + 1000);
    CHECK(!ws_keyboard_repeat(&kb, t + 999, &rep));
    CHECK(ws_keyboard_repeat(&kb, t + 1000, &rep));
    CHECK(ws_keyboard_wake_time(&kb) == t + 1300);

    keyboard_init(&kb, 0, 0);
    keys[0] = 0x04;
    make_report(report, 0x00, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t, in);
    CHECK(n == 1 && in[0].key_code == 0x00);
    uint64_t t2 = t + UINT64_C(600000000);
    keys[0] = 0x04;
    keys[1] = 0x05;
    make_report(report, 0x00, keys, 2);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t2, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x0B && in[0].down == 1);
    CHECK(ws_keyboard_wake_time(&kb) == t2 + UINT64_C(500000000));
    CHECK(ws_keyboard_repeat(&kb, t2 + UINT64_C(500000000), &rep));
    CHECK(rep.key_code == 0x0B && rep.repeat == 1);

    keys[0] = 0x04;
    make_report(report, 0x00, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t2 + UINT64_C(600000000), in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x0B && in[0].down == 0);
    CHECK(ws_keyboard_wake_time(&kb) == 0);
    CHECK(!ws_keyboard_repeat(&kb, t2 + UINT64_C(2000000000), &rep));

    keyboard_init(&kb, 0, 0);
    keys[0] = 0x05;
    keys[1] = 0x06;
    keys[2] = 0x07;
    make_report(report, 0x00, keys, 3);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t, in);
    CHECK(n == 3);
    CHECK(ws_keyboard_repeat(&kb, t + UINT64_C(500000000), &rep));
    CHECK(rep.key_code == 0x02 && rep.repeat == 1);

    keyboard_init(&kb, 0, 0);
    keys[0] = 0x05;
    make_report(report, 0x00, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t, in);
    CHECK(n == 1);
    uint64_t keep = ws_keyboard_wake_time(&kb);
    keys[0] = 0x05;
    keys[1] = 0x46;
    make_report(report, 0x00, keys, 2);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t + NS_PER_MS, in);
    CHECK(n == 0);
    CHECK(ws_keyboard_wake_time(&kb) == keep);
    keys[0] = 0x05;
    keys[1] = 0xE1;
    make_report(report, 0x02, keys, 2);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t + 2 * NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 0x38 && in[0].down == 1);
    CHECK(ws_keyboard_wake_time(&kb) == keep);
    CHECK(ws_keyboard_repeat(&kb, keep, &rep));
    CHECK(rep.key_code == 0x0B && rep.modifiers == WS_MOD_SHIFT && rep.repeat == 1);

    keyboard_init(&kb, 0, 0);
    make_report(report, 0x02, NULL, 0);
    (void)ws_keyboard_report(&kb, &keys_of, report, 8, t, in);
    keys[0] = 0x50;
    make_report(report, 0x02, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, t + NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x7B && in[0].down == 1 &&
          in[0].modifiers == (WS_MOD_SHIFT | WS_MOD_KEYPAD | WS_MOD_FUNCTION));
    CHECK(ws_keyboard_modifiers(&kb) == WS_MOD_SHIFT);
    uint64_t arrow_due = t + NS_PER_MS + UINT64_C(500000000);
    CHECK(ws_keyboard_repeat(&kb, arrow_due, &rep));
    CHECK(rep.key_code == 0x7B && rep.repeat == 1 &&
          rep.modifiers == (WS_MOD_SHIFT | WS_MOD_KEYPAD | WS_MOD_FUNCTION));
    uint64_t arrow_next = arrow_due + UINT64_C(84000000);

    make_report(report, 0x00, keys, 1);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, arrow_due + NS_PER_MS, in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].key_code == 0x38 && in[0].down == 0 &&
          in[0].modifiers == 0);
    CHECK(ws_keyboard_modifiers(&kb) == 0);
    CHECK(ws_keyboard_wake_time(&kb) == arrow_next);
    CHECK(ws_keyboard_repeat(&kb, arrow_next, &rep));
    CHECK(rep.key_code == 0x7B && rep.repeat == 1 &&
          rep.modifiers == (WS_MOD_KEYPAD | WS_MOD_FUNCTION));

    make_report(report, 0x00, NULL, 0);
    n = ws_keyboard_report(&kb, &keys_of, report, 8, arrow_next + UINT64_C(84000000), in);
    CHECK(n == 1);
    CHECK(in[0].type == WS_INPUT_KEY && in[0].key_code == 0x7B && in[0].down == 0 &&
          in[0].modifiers == (WS_MOD_KEYPAD | WS_MOD_FUNCTION));
    CHECK(ws_keyboard_wake_time(&kb) == 0);
}

static void test_mouse_basic(void)
{
    struct ws_mouse m = mouse_at(10.0, 10.0);
    struct ws_rect one[1] = {{0, 0, 100, 100}};
    struct ws_input in[WS_HID_INPUTS_MAX];
    uint8_t mr[4];
    uint64_t t = UINT64_C(9000000000);

    make_mouse(mr, 0x05, 3, -2, 1);
    size_t n = ws_mouse_report(&m, &buttons_of, mr, 4, t, WS_MOD_SHIFT, one, 1, in);
    CHECK(n == 4);
    CHECK(in[0].type == WS_INPUT_POINTER && in[0].x == 13.0 && in[0].y == 8.0 &&
          in[0].delta_x == 3.0 && in[0].delta_y == -2.0 && in[0].modifiers == WS_MOD_SHIFT &&
          in[0].time_ns == t);
    CHECK(m.x == 13.0 && m.y == 8.0 && m.buttons == 0x05);
    CHECK(in[1].type == WS_INPUT_BUTTON && in[1].button == 0 && in[1].down == 1 &&
          in[1].pressure == 1.0f && in[1].modifiers == WS_MOD_SHIFT);
    CHECK(in[2].type == WS_INPUT_BUTTON && in[2].button == 2 && in[2].down == 1 &&
          in[2].pressure == 1.0f && in[2].modifiers == WS_MOD_SHIFT);
    CHECK(in[3].type == WS_INPUT_SCROLL && in[3].delta_y == 1.0 && in[3].delta_x == 0.0 &&
          in[3].modifiers == WS_MOD_SHIFT && in[3].time_ns == t);

    make_mouse(mr, 0x00, -1, 2, -1);
    n = ws_mouse_report(&m, &buttons_of, mr, 4, t + NS_PER_MS, 0, one, 1, in);
    CHECK(n == 4);
    CHECK(in[0].type == WS_INPUT_POINTER && in[0].x == 12.0 && in[0].y == 10.0 &&
          in[0].delta_x == -1.0 && in[0].delta_y == 2.0);
    CHECK(in[1].type == WS_INPUT_BUTTON && in[1].button == 0 && in[1].down == 0 &&
          in[1].pressure == 0.0f);
    CHECK(in[2].type == WS_INPUT_BUTTON && in[2].button == 2 && in[2].down == 0 &&
          in[2].pressure == 0.0f);
    CHECK(in[3].type == WS_INPUT_SCROLL && in[3].delta_y == -1.0);
    CHECK(m.buttons == 0);

    m.buttons = 0;
    make_mouse(mr, 0x07, 0, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, t, 0, one, 1, in);
    CHECK(n == 3);
    CHECK(in[0].type == WS_INPUT_BUTTON && in[0].button == 0 && in[0].down == 1);
    CHECK(in[1].type == WS_INPUT_BUTTON && in[1].button == 1 && in[1].down == 1 &&
          in[1].pressure == 1.0f);
    CHECK(in[2].type == WS_INPUT_BUTTON && in[2].button == 2 && in[2].down == 1);
    CHECK(m.buttons == 0x07);

    make_mouse(mr, 0xFF, 0, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 4, t, 0, one, 1, in);
    CHECK(n == 0);
    CHECK(m.buttons == 0x07);

    make_mouse(mr, 0x07, 0, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 4, t, 0, one, 1, in);
    CHECK(n == 0);
}

static void test_mouse_short(void)
{
    struct ws_mouse m = mouse_at(13.0, 8.0);
    struct ws_rect one[1] = {{0, 0, 100, 100}};
    struct ws_input in[WS_HID_INPUTS_MAX];
    struct ws_mouse before = m;
    uint8_t mr[4];

    make_mouse(mr, 0x06, 5, 5, 2);
    for (size_t len = 0; len < 3; len++) {
        size_t n = ws_mouse_report(&m, &buttons_of, mr, len, UINT64_C(9100000000), 0, one, 1, in);
        CHECK(n == 0);
        CHECK(memcmp(&m, &before, sizeof m) == 0);
    }
}

static void test_mouse_edges(void)
{
    struct ws_rect one[1] = {{10, 20, 100, 50}};
    struct ws_rect two[2] = {{0, 0, 100, 100}, {100, 0, 100, 100}};
    struct ws_rect stacked[2] = {{0, 0, 100, 50}, {0, 50, 100, 50}};
    struct ws_mouse m;
    struct ws_input in[WS_HID_INPUTS_MAX];
    uint8_t mr[4];
    size_t n;

    m = mouse_at(50.0, 40.0);
    make_mouse(mr, 0, 0, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, one, 1, in);
    CHECK(n == 0);
    CHECK(m.x == 50.0 && m.y == 40.0);

    m = mouse_at(50.0, 40.0);
    make_mouse(mr, 0, -100, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, one, 1, in);
    CHECK(n == 1 && in[0].type == WS_INPUT_POINTER && in[0].x == 10.0 && in[0].y == 40.0 &&
          in[0].delta_x == -100.0 && in[0].delta_y == 0.0);
    CHECK(m.x == 10.0 && m.y == 40.0);

    make_mouse(mr, 0, 120, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, one, 1, in);
    CHECK(n == 1 && in[0].x == 109.0 && in[0].y == 40.0 && in[0].delta_x == 120.0);

    make_mouse(mr, 0, 5, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, one, 1, in);
    CHECK(n == 1 && in[0].x == 109.0 && in[0].y == 40.0 && in[0].delta_x == 5.0);

    m = mouse_at(50.0, 40.0);
    make_mouse(mr, 0, 0, -100, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, one, 1, in);
    CHECK(n == 1 && in[0].x == 50.0 && in[0].y == 20.0 && in[0].delta_y == -100.0);

    make_mouse(mr, 0, 0, 120, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, one, 1, in);
    CHECK(n == 1 && in[0].x == 50.0 && in[0].y == 69.0 && in[0].delta_y == 120.0);

    make_mouse(mr, 0, 0, 5, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, one, 1, in);
    CHECK(n == 1 && in[0].x == 50.0 && in[0].y == 69.0 && in[0].delta_y == 5.0);

    m = mouse_at(50.0, 40.0);
    make_mouse(mr, 0, 120, 120, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, one, 1, in);
    CHECK(n == 1 && in[0].x == 109.0 && in[0].y == 69.0 && in[0].delta_x == 120.0 &&
          in[0].delta_y == 120.0);

    m = mouse_at(50.0, 40.0);
    make_mouse(mr, 0, -120, -120, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, one, 1, in);
    CHECK(n == 1 && in[0].x == 10.0 && in[0].y == 20.0 && in[0].delta_x == -120.0 &&
          in[0].delta_y == -120.0);

    m = mouse_at(99.0, 50.0);
    make_mouse(mr, 0, 1, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, two, 2, in);
    CHECK(n == 1 && in[0].x == 100.0 && in[0].y == 50.0 && in[0].delta_x == 1.0);

    m = mouse_at(100.0, 50.0);
    make_mouse(mr, 0, 5, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, two, 2, in);
    CHECK(n == 1 && in[0].x == 105.0 && in[0].y == 50.0);

    m = mouse_at(199.0, 50.0);
    make_mouse(mr, 0, 5, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, two, 2, in);
    CHECK(n == 1 && in[0].x == 199.0 && in[0].y == 50.0 && in[0].delta_x == 5.0);

    m = mouse_at(0.0, 50.0);
    make_mouse(mr, 0, -5, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, two, 2, in);
    CHECK(n == 1 && in[0].x == 0.0 && in[0].y == 50.0 && in[0].delta_x == -5.0);

    m = mouse_at(50.0, 99.0);
    make_mouse(mr, 0, 0, 5, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, two, 2, in);
    CHECK(n == 1 && in[0].x == 50.0 && in[0].y == 99.0 && in[0].delta_y == 5.0);

    m = mouse_at(150.0, 99.0);
    make_mouse(mr, 0, 0, 5, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, two, 2, in);
    CHECK(n == 1 && in[0].x == 150.0 && in[0].y == 99.0 && in[0].delta_y == 5.0);

    m = mouse_at(50.0, 49.0);
    make_mouse(mr, 0, 0, 1, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9200000000), 0, stacked, 2, in);
    CHECK(n == 1 && in[0].x == 50.0 && in[0].y == 50.0 && in[0].delta_y == 1.0);
}

static void test_mouse_display_changes(void)
{
    struct ws_rect both[2] = {{0, 0, 100, 100}, {100, 0, 100, 100}};
    struct ws_rect left_only[1] = {{0, 0, 100, 100}};
    struct ws_rect first_far[2] = {{200, 200, 50, 50}, {500, 500, 50, 50}};
    struct ws_mouse m;
    struct ws_input in[WS_HID_INPUTS_MAX];
    uint8_t mr[4];
    size_t n;

    m = mouse_at(150.0, 50.0);
    make_mouse(mr, 0, -1, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9300000000), 0, left_only, 1, in);
    CHECK(n == 1 && in[0].type == WS_INPUT_POINTER);
    CHECK(in[0].x == 98.0 && in[0].y == 50.0 && in[0].delta_x == -1.0 && in[0].delta_y == 0.0);
    CHECK(point_on(left_only, 1, m.x, m.y));

    m = mouse_at(150.0, 80.0);
    make_mouse(mr, 0, 1, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9300000000), 0, first_far, 2, in);
    CHECK(n == 1 && in[0].x == 201.0 && in[0].y == 200.0 && in[0].delta_x == 1.0);
    CHECK(point_on(first_far, 2, m.x, m.y));

    m = mouse_at(13.0, 8.0);
    make_mouse(mr, 0x01, 5, 5, 2);
    n = ws_mouse_report(&m, &buttons_of, mr, 4, UINT64_C(9300000000), 0, NULL, 0, in);
    CHECK(n == 2);
    CHECK(in[0].type == WS_INPUT_BUTTON && in[0].button == 0 && in[0].down == 1);
    CHECK(in[1].type == WS_INPUT_SCROLL && in[1].delta_y == 2.0);
    CHECK(m.x == 13.0 && m.y == 8.0 && m.buttons == 0x01);

    m = mouse_at(150.0, 50.0);
    make_mouse(mr, 0, 1, 0, 0);
    n = ws_mouse_report(&m, &buttons_of, mr, 3, UINT64_C(9300000000), 0, both, 2, in);
    CHECK(n == 1 && in[0].x == 151.0 && in[0].y == 50.0);
}

static void test_keys_of_two(void)
{
    struct ws_keyboard kb;
    struct ws_keyboard_device one = {0};
    struct ws_keyboard_device two = {0};
    struct ws_input in;
    const uint64_t t = UINT64_C(1000000000);
    ws_keyboard_init(&kb, 0, 0);

    // The shift of one and the letter of the other.
    CHECK(ws_keyboard_key(&kb, &one, 0xE1, true, t, &in) && in.type == WS_INPUT_MODIFIERS);
    CHECK(ws_keyboard_key(&kb, &two, 0x04, true, t + 1, &in));
    CHECK(in.type == WS_INPUT_KEY && in.down == 1 && in.key_code == 0);
    CHECK(in.modifiers == WS_MOD_SHIFT && in.time_ns == t + 1);

    // The same again, and keys that are not held.
    CHECK(!ws_keyboard_key(&kb, &two, 0x04, true, t + 2, &in));
    CHECK(!ws_keyboard_key(&kb, &two, 0x05, false, t + 2, &in));
    CHECK(!ws_keyboard_key(&kb, &two, 0x01, true, t + 2, &in));

    // Both hold the letter: one down, and an up with the last. It repeats until then.
    CHECK(!ws_keyboard_key(&kb, &one, 0x04, true, t + 3, &in));
    CHECK(!ws_keyboard_key(&kb, &two, 0x04, false, t + 4, &in));
    CHECK(ws_keyboard_wake_time(&kb) == t + 1 + 500 * NS_PER_MS);
    CHECK(ws_keyboard_key(&kb, &one, 0x04, false, t + 5, &in) && in.down == 0);
    CHECK(ws_keyboard_wake_time(&kb) == 0);

    // Both shifts of one kind: the state ends with the last.
    CHECK(!ws_keyboard_key(&kb, &two, 0xE1, true, t + 6, &in));
    CHECK(!ws_keyboard_key(&kb, &one, 0xE1, false, t + 7, &in));
    CHECK(ws_keyboard_modifiers(&kb) == WS_MOD_SHIFT);
    CHECK(ws_keyboard_key(&kb, &two, 0xE1, false, t + 8, &in) && in.modifiers == 0);

    // Caps lock is one state, which a device that goes does not take along.
    CHECK(ws_keyboard_key(&kb, &one, 0x39, true, t + 9, &in) && in.type == WS_INPUT_MODIFIERS);
    CHECK(!ws_keyboard_release(&kb, &one, t + 10, &in));
    CHECK(ws_keyboard_modifiers(&kb) == WS_MOD_CAPS_LOCK);
    CHECK(ws_keyboard_key(&kb, &two, 0x39, true, t + 11, &in) && in.modifiers == 0);
    CHECK(!ws_keyboard_key(&kb, &two, 0x39, false, t + 12, &in));

    // More than six keys, and a device that is pulled: all but what the other holds too go up,
    // the modifiers last.
    for (uint8_t usage = 0x04; usage < 0x0E; usage++)
        CHECK(ws_keyboard_key(&kb, &one, usage, true, t + 13, &in));
    CHECK(ws_keyboard_key(&kb, &one, 0xE0, true, t + 13, &in));
    CHECK(!ws_keyboard_key(&kb, &two, 0x06, true, t + 13, &in));
    size_t ups = 0;
    while (ws_keyboard_release(&kb, &one, t + 14, &in)) {
        CHECK(in.down == 0 && in.time_ns == t + 14);
        CHECK(in.type == (ups == 9 ? WS_INPUT_MODIFIERS : WS_INPUT_KEY));
        CHECK(in.key_code != ws_key_code(0x06));
        CHECK(in.modifiers == (ups == 9 ? 0 : WS_MOD_CONTROL));
        ups++;
    }
    CHECK(ups == 10);
    CHECK(ws_keyboard_key(&kb, &two, 0x06, false, t + 15, &in));
    const struct ws_keyboard_device none = {0};
    CHECK(memcmp(&one, &none, sizeof none) == 0 && memcmp(&two, &none, sizeof none) == 0);
}

static void test_mouse_of_two(void)
{
    const struct ws_rect both[2] = {{0, 0, 100, 100}, {100, 0, 100, 100}};
    struct ws_mouse m = mouse_at(99.0, 50.0);
    struct ws_mouse_device one = {0};
    struct ws_mouse_device two = {0};
    struct ws_input in;

    // Parts of a point add up, over the border of two displays too.
    for (int i = 0; i < 4; i++)
        CHECK(ws_mouse_move(&m, 0.25, 0, 1, 0, both, 2, &in) && in.delta_x == 0.25);
    CHECK(m.x == 100.0 && m.y == 50.0);
    // At an edge it stays, and does not go back to the start of the point.
    m = mouse_at(198.75, 50.0);
    CHECK(ws_mouse_move(&m, 0.5, 0, 1, 0, both, 2, &in) && m.x == 199.25);
    CHECK(ws_mouse_move(&m, 3.5, 0, 1, 0, both, 2, &in) && m.x == 199.25 && in.x == 199.25);
    CHECK(ws_mouse_move(&m, -0.25, 0, 1, 0, both, 2, &in) && m.x == 199.0);
    CHECK(!ws_mouse_move(&m, NAN, 0, 1, 0, both, 2, &in));
    CHECK(!ws_mouse_move(&m, 0, INFINITY, 1, 0, both, 2, &in));
    CHECK(!ws_mouse_move(&m, 0, 0, 1, 0, both, 2, &in));
    CHECK(ws_mouse_move(&m, 1e300, -1e300, 1, 0, both, 2, &in) && m.x == 199.0 && m.y == 0);

    // A button that both hold, and the last of 32.
    CHECK(ws_mouse_buttons(&m, &one, 0x80000001u, 2, WS_MOD_SHIFT, &in));
    CHECK(in.type == WS_INPUT_BUTTON && in.button == 0 && in.down == 1 && in.pressure == 1.0f);
    CHECK(in.modifiers == WS_MOD_SHIFT && in.time_ns == 2);
    CHECK(ws_mouse_buttons(&m, &one, 0x80000001u, 2, 0, &in) && in.button == 31);
    CHECK(!ws_mouse_buttons(&m, &one, 0x80000001u, 2, 0, &in));
    CHECK(!ws_mouse_buttons(&m, &two, 1, 3, 0, &in));
    CHECK(ws_mouse_buttons(&m, &one, 0, 4, 0, &in) && in.button == 31 && in.down == 0);
    CHECK(!ws_mouse_buttons(&m, &one, 0, 4, 0, &in) && m.buttons == 1);
    CHECK(ws_mouse_buttons(&m, &two, 0, 5, 0, &in) && in.button == 0 && in.pressure == 0.0f);
    CHECK(m.buttons == 0);
}

int events_check(unsigned long *all); // events.c
int merge_check(unsigned long *all);  // merge.c

int main(void)
{
    test_key_codes();
    test_claim_45_sequences();
    test_twenty_inputs();
    test_modifier_pairs();
    test_caps_lock();
    test_ignored_and_duplicates();
    test_invalid_and_short();
    test_key_extras();
    test_repeat();
    test_mouse_basic();
    test_mouse_short();
    test_mouse_edges();
    test_mouse_display_changes();
    test_keys_of_two();
    test_mouse_of_two();
    failed += (unsigned long)events_check(&checks);
    failed += (unsigned long)merge_check(&checks);

    printf("skylight_hid: %lu checks, %lu failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
