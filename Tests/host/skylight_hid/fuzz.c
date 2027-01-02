/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Fuzzer for ws_hid.c: arbitrary keyboard and mouse reports must never write
 * more than WS_HID_INPUTS_MAX inputs, every key down must get its up when an
 * empty report follows, and the pointer must stay in a display.
 */

#include "ws_hid.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef WS_HID_FUZZ_STANDALONE
#include <time.h>
#endif

static _Noreturn void fuzz_fail(int line, const char *what)
{
    fprintf(stderr, "skylight_hid fuzz: invariant failed at line %d: %s\n", line, what);
    abort();
}

#define FZ_CHECK(cond)                                                                             \
    do {                                                                                           \
        if (!(cond))                                                                               \
            fuzz_fail(__LINE__, #cond);                                                            \
    } while (0)

static void release_count(const struct ws_input *in, unsigned long down_count[256])
{
    FZ_CHECK(in->type == WS_INPUT_KEY || in->type == WS_INPUT_MODIFIERS);
    if (in->type != WS_INPUT_KEY)
        return;
    FZ_CHECK(in->down == 0 && in->repeat == 0 && in->key_code < 256);
    FZ_CHECK(down_count[in->key_code] > 0);
    down_count[in->key_code]--;
}

static void fuzz_case(const uint8_t *data, size_t size)
{
    struct ws_keyboard kb;
    struct ws_keyboard_device keys[2] = {0};
    struct ws_mouse mouse;
    struct ws_mouse_device buttons[2] = {0};
    struct ws_rect displays[2];
    size_t display_count;
    unsigned long down_count[256];
    size_t offset = 5;
    uint64_t now = UINT64_C(1000000000);
    unsigned turn = 0;

    memset(&mouse, 0, sizeof mouse);
    memset(displays, 0, sizeof displays);
    memset(down_count, 0, sizeof down_count);
    display_count = size > 0 ? (size_t)(data[0] % 3u) : 1u;

    if (display_count >= 1) {
        int32_t w = size > 1 ? (int32_t)(1 + data[1] % 64u) : 80;
        int32_t h = size > 2 ? (int32_t)(1 + data[2] % 64u) : 60;
        displays[0] = (struct ws_rect){0, 0, w, h};
        if (display_count == 2) {
            int32_t w2 = size > 3 ? (int32_t)(1 + data[3] % 64u) : 40;
            int32_t h2 = size > 4 ? (int32_t)(1 + data[4] % 64u) : 30;
            displays[1] = (struct ws_rect){w, 0, w2, h2};
        }
        mouse.x = (double)(displays[0].width / 2);
        mouse.y = (double)(displays[0].height / 2);
    }
    ws_keyboard_init(&kb, 0, 0);

    while (offset < size) {
        struct ws_input in[WS_HID_INPUTS_MAX];
        size_t consumed;

        if ((turn & 1u) == 0) {
            uint8_t report[8] = {0};
            size_t len = size - offset < sizeof report ? size - offset : sizeof report;
            consumed = len;
            memcpy(report, data + offset, len);
            size_t n = ws_keyboard_report(&kb, &keys[turn >> 1 & 1], report, len, now, in);
            FZ_CHECK(n <= WS_HID_INPUTS_MAX);
            for (size_t i = 0; i < n; i++) {
                FZ_CHECK(in[i].type == WS_INPUT_KEY || in[i].type == WS_INPUT_MODIFIERS);
                FZ_CHECK(in[i].time_ns == now);
                if (in[i].type == WS_INPUT_KEY) {
                    FZ_CHECK(in[i].key_code < 256);
                    if (in[i].repeat == 0) {
                        if (in[i].down != 0) {
                            down_count[in[i].key_code]++;
                        }
                        else {
                            FZ_CHECK(down_count[in[i].key_code] > 0);
                            down_count[in[i].key_code]--;
                        }
                    }
                }
            }
            struct ws_input rep;
            if (ws_keyboard_repeat(&kb, now, &rep)) {
                FZ_CHECK(rep.type == WS_INPUT_KEY && rep.down == 1 && rep.repeat == 1);
                FZ_CHECK(rep.time_ns == now);
                FZ_CHECK(rep.key_code < 256);
            }
        }
        else {
            uint8_t report[4] = {0};
            size_t len = size - offset < sizeof report ? size - offset : sizeof report;
            consumed = len;
            memcpy(report, data + offset, len);
            size_t n = ws_mouse_report(&mouse, &buttons[turn >> 1 & 1], report, len, now, 0,
                                       display_count > 0 ? displays : NULL, display_count, in);
            FZ_CHECK(n <= WS_HID_INPUTS_MAX);
            for (size_t i = 0; i < n; i++) {
                FZ_CHECK(in[i].type == WS_INPUT_POINTER || in[i].type == WS_INPUT_BUTTON ||
                         in[i].type == WS_INPUT_SCROLL);
                FZ_CHECK(in[i].time_ns == now);
                if (display_count > 0 && in[i].type == WS_INPUT_POINTER) {
                    bool found = false;
                    for (size_t d = 0; d < display_count; d++) {
                        if (ws_rect_contains(displays[d], in[i].x, in[i].y))
                            found = true;
                    }
                    FZ_CHECK(found);
                }
            }
            if (display_count > 0) {
                bool found = false;
                for (size_t d = 0; d < display_count; d++) {
                    if (ws_rect_contains(displays[d], mouse.x, mouse.y))
                        found = true;
                }
                FZ_CHECK(found);
            }
        }
        offset += consumed;
        now += UINT64_C(100000000);
        turn++;
    }

    // One lets go by a report, and the other is pulled.
    uint8_t empty[8] = {0};
    struct ws_input in[WS_HID_INPUTS_MAX];
    size_t n = ws_keyboard_report(&kb, &keys[0], empty, sizeof empty, now, in);
    FZ_CHECK(n <= WS_HID_INPUTS_MAX);
    for (size_t i = 0; i < n; i++)
        release_count(&in[i], down_count);
    while (ws_keyboard_release(&kb, &keys[1], now, in))
        release_count(in, down_count);
    FZ_CHECK((ws_keyboard_modifiers(&kb) & ~(uint32_t)WS_MOD_CAPS_LOCK) == 0);
    FZ_CHECK(ws_keyboard_wake_time(&kb) == 0);
    for (size_t k = 0; k < 256; k++)
        FZ_CHECK(down_count[k] == 0);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (data == NULL && size != 0)
        return 0;
    fuzz_case(data, size);
    return 0;
}

#ifdef WS_HID_FUZZ_STANDALONE
static uint64_t xorshift64(uint64_t *state)
{
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

int main(void)
{
    uint64_t state = UINT64_C(0x9E3779B97F4A7C15);
    unsigned long long cases = 0;
    clock_t start = clock();

    do {
        uint8_t buf[192];
        size_t len = (size_t)(xorshift64(&state) % (sizeof buf + 1));
        for (size_t i = 0; i < len; i++)
            buf[i] = (uint8_t)xorshift64(&state);
        (void)LLVMFuzzerTestOneInput(buf, len);
        cases++;
    } while (clock() - start < 2 * CLOCKS_PER_SEC);

    printf("skylight_hid: fuzz %llu cases, 0 failed\n", cases);
    return 0;
}
#endif
