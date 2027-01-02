// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_hid.h"

#include <math.h>
#include <string.h>

#define WS_HID_REPORT_SIZE 8u
#define WS_HID_DEFAULT_DELAY_NS UINT64_C(500000000)
#define WS_HID_DEFAULT_REPEAT_NS UINT64_C(84000000)
#define WS_HID_CAPS_LOCK_USAGE 0x39u
#define WS_HID_TOO_MANY_KEYS 1u
#define WS_HID_FIRST_MODIFIER 0xE0u
#define WS_HID_LAST_MODIFIER 0xE7u

static uint64_t sat_add(uint64_t a, uint64_t b)
{
    if (a > UINT64_MAX - b)
        return UINT64_MAX;
    return a + b;
}

static bool is_modifier(uint8_t usage)
{
    return usage >= WS_HID_FIRST_MODIFIER && usage <= WS_HID_LAST_MODIFIER;
}

static uint32_t key_extra_modifiers(uint8_t usage)
{
    if (usage >= 0x4Fu && usage <= 0x52u)
        return WS_MOD_KEYPAD | WS_MOD_FUNCTION;
    if ((usage >= 0x53u && usage <= 0x63u) || usage == 0x67u)
        return WS_MOD_KEYPAD;
    if ((usage >= 0x3Au && usage <= 0x45u) || (usage >= 0x4Au && usage <= 0x4Eu) ||
        (usage >= 0x68u && usage <= 0x6Fu))
        return WS_MOD_FUNCTION;
    return 0;
}

static bool device_holds(const struct ws_keyboard_device *device, uint8_t usage)
{
    return (device->held[usage / 64u] >> (usage % 64u) & 1u) != 0;
}

void ws_keyboard_init(struct ws_keyboard *keyboard, uint64_t repeat_delay_ns, uint64_t repeat_ns)
{
    if (keyboard == NULL)
        return;
    memset(keyboard, 0, sizeof *keyboard);
    keyboard->repeat_delay_ns = repeat_delay_ns != 0 ? repeat_delay_ns : WS_HID_DEFAULT_DELAY_NS;
    keyboard->repeat_ns = repeat_ns != 0 ? repeat_ns : WS_HID_DEFAULT_REPEAT_NS;
}

bool ws_keyboard_key(struct ws_keyboard *keyboard, struct ws_keyboard_device *device, uint8_t usage,
                     bool down, uint64_t time_ns, struct ws_input *out)
{
    if (keyboard == NULL || device == NULL || out == NULL)
        return false;
    const int32_t code = ws_key_code(usage);
    uint16_t *holders = &keyboard->holders[usage];
    if (code < 0 || device_holds(device, usage) == down || (down && *holders == UINT16_MAX))
        return false;
    device->held[usage / 64u] ^= UINT64_C(1) << (usage % 64u);
    *holders = (uint16_t)(down ? *holders + 1 : *holders - 1);
    if (*holders != (down ? 1 : 0))
        return false;

    const bool caps_lock = usage == WS_HID_CAPS_LOCK_USAGE;
    if (caps_lock && !down)
        return false;
    if (caps_lock)
        keyboard->caps_lock = !keyboard->caps_lock;
    memset(out, 0, sizeof *out);
    out->type = caps_lock || is_modifier(usage) ? WS_INPUT_MODIFIERS : WS_INPUT_KEY;
    out->key_code = (uint16_t)code;
    out->down = down;
    out->modifiers = ws_keyboard_modifiers(keyboard) | key_extra_modifiers(usage);
    out->time_ns = time_ns;
    if (out->type == WS_INPUT_MODIFIERS)
        return true;
    if (down) {
        keyboard->repeat_usage = usage;
        keyboard->repeating = true;
        keyboard->repeat_at = sat_add(time_ns, keyboard->repeat_delay_ns);
    }
    else if (usage == keyboard->repeat_usage) {
        keyboard->repeating = false;
    }
    return true;
}

bool ws_keyboard_release(struct ws_keyboard *keyboard, struct ws_keyboard_device *device,
                         uint64_t time_ns, struct ws_input *out)
{
    if (keyboard == NULL || device == NULL || out == NULL)
        return false;
    for (unsigned usage = 0; usage < 256; usage++) { // the modifiers are the last
        if (ws_keyboard_key(keyboard, device, (uint8_t)usage, false, time_ns, out))
            return true;
    }
    return false;
}

size_t ws_keyboard_report(struct ws_keyboard *keyboard, struct ws_keyboard_device *device,
                          const uint8_t *report, size_t length, uint64_t time_ns,
                          struct ws_input out[WS_HID_INPUTS_MAX])
{
    if (keyboard == NULL || device == NULL || report == NULL || out == NULL ||
        length < WS_HID_REPORT_SIZE)
        return 0;

    struct ws_keyboard_device next = {0};
    for (size_t i = 2; i < WS_HID_REPORT_SIZE; i++) {
        const uint8_t usage = report[i];
        if (usage == WS_HID_TOO_MANY_KEYS)
            return 0;
        if (!is_modifier(usage) && ws_key_code(usage) >= 0)
            next.held[usage / 64u] |= UINT64_C(1) << (usage % 64u);
    }

    // Keys that went up come first, while the modifiers are still the old ones.
    size_t n = 0;
    for (unsigned usage = 0; usage < WS_HID_FIRST_MODIFIER; usage++) {
        if (!device_holds(&next, (uint8_t)usage))
            n += ws_keyboard_key(keyboard, device, (uint8_t)usage, false, time_ns, &out[n]);
    }
    for (unsigned bit = 0; bit < 8; bit++)
        n += ws_keyboard_key(keyboard, device, (uint8_t)(WS_HID_FIRST_MODIFIER + bit),
                             (report[0] >> bit & 1u) != 0, time_ns, &out[n]);
    if (device_holds(&next, WS_HID_CAPS_LOCK_USAGE))
        n += ws_keyboard_key(keyboard, device, WS_HID_CAPS_LOCK_USAGE, true, time_ns, &out[n]);
    for (size_t i = 2; i < WS_HID_REPORT_SIZE; i++) {
        if (device_holds(&next, report[i]))
            n += ws_keyboard_key(keyboard, device, report[i], true, time_ns, &out[n]);
    }
    return n;
}

bool ws_keyboard_repeat(struct ws_keyboard *keyboard, uint64_t now, struct ws_input *out)
{
    if (keyboard == NULL || out == NULL || !keyboard->repeating || now < keyboard->repeat_at)
        return false;
    const uint8_t usage = keyboard->repeat_usage;
    memset(out, 0, sizeof *out);
    out->type = WS_INPUT_KEY;
    out->key_code = (uint16_t)ws_key_code(usage);
    out->down = 1;
    out->repeat = 1;
    out->modifiers = ws_keyboard_modifiers(keyboard) | key_extra_modifiers(usage);
    out->time_ns = now;

    uint64_t next = sat_add(keyboard->repeat_at, keyboard->repeat_ns);
    if (next <= now)
        next = sat_add(now, keyboard->repeat_ns);
    keyboard->repeat_at = next;
    return true;
}

uint64_t ws_keyboard_wake_time(const struct ws_keyboard *keyboard)
{
    if (keyboard == NULL || !keyboard->repeating)
        return 0;
    return keyboard->repeat_at;
}

int32_t ws_key_code(uint8_t usage)
{
    switch (usage) {
    case 0x04:
        return 0x00; // a
    case 0x05:
        return 0x0B; // b
    case 0x06:
        return 0x08; // c
    case 0x07:
        return 0x02; // d
    case 0x08:
        return 0x0E; // e
    case 0x09:
        return 0x03; // f
    case 0x0A:
        return 0x05; // g
    case 0x0B:
        return 0x04; // h
    case 0x0C:
        return 0x22; // i
    case 0x0D:
        return 0x26; // j
    case 0x0E:
        return 0x28; // k
    case 0x0F:
        return 0x25; // l
    case 0x10:
        return 0x2E; // m
    case 0x11:
        return 0x2D; // n
    case 0x12:
        return 0x1F; // o
    case 0x13:
        return 0x23; // p
    case 0x14:
        return 0x0C; // q
    case 0x15:
        return 0x0F; // r
    case 0x16:
        return 0x01; // s
    case 0x17:
        return 0x11; // t
    case 0x18:
        return 0x20; // u
    case 0x19:
        return 0x09; // v
    case 0x1A:
        return 0x0D; // w
    case 0x1B:
        return 0x07; // x
    case 0x1C:
        return 0x10; // y
    case 0x1D:
        return 0x06; // z

    case 0x1E:
        return 0x12; // 1
    case 0x1F:
        return 0x13; // 2
    case 0x20:
        return 0x14; // 3
    case 0x21:
        return 0x15; // 4
    case 0x22:
        return 0x17; // 5
    case 0x23:
        return 0x16; // 6
    case 0x24:
        return 0x1A; // 7
    case 0x25:
        return 0x1C; // 8
    case 0x26:
        return 0x19; // 9
    case 0x27:
        return 0x1D; // 0

    case 0x28:
        return 0x24; // return
    case 0x29:
        return 0x35; // escape
    case 0x2A:
        return 0x33; // delete (backspace)
    case 0x2B:
        return 0x30; // tab
    case 0x2C:
        return 0x31; // space
    case 0x2D:
        return 0x1B; // minus
    case 0x2E:
        return 0x18; // equal
    case 0x2F:
        return 0x21; // left bracket
    case 0x30:
        return 0x1E; // right bracket
    case 0x31:
        return 0x2A; // backslash
    case 0x33:
        return 0x29; // semicolon
    case 0x34:
        return 0x27; // quote
    case 0x35:
        return 0x32; // grave
    case 0x36:
        return 0x2B; // comma
    case 0x37:
        return 0x2F; // period
    case 0x38:
        return 0x2C; // slash
    case 0x39:
        return 0x39; // caps lock

    case 0x3A:
        return 0x7A; // F1
    case 0x3B:
        return 0x78; // F2
    case 0x3C:
        return 0x63; // F3
    case 0x3D:
        return 0x76; // F4
    case 0x3E:
        return 0x60; // F5
    case 0x3F:
        return 0x61; // F6
    case 0x40:
        return 0x62; // F7
    case 0x41:
        return 0x64; // F8
    case 0x42:
        return 0x65; // F9
    case 0x43:
        return 0x6D; // F10
    case 0x44:
        return 0x67; // F11
    case 0x45:
        return 0x6F; // F12

    case 0x4A:
        return 0x73; // home
    case 0x4B:
        return 0x74; // page up
    case 0x4C:
        return 0x75; // forward delete
    case 0x4D:
        return 0x77; // end
    case 0x4E:
        return 0x79; // page down
    case 0x4F:
        return 0x7C; // right arrow
    case 0x50:
        return 0x7B; // left arrow
    case 0x51:
        return 0x7D; // down arrow
    case 0x52:
        return 0x7E; // up arrow

    case 0x53:
        return 0x47; // keypad clear
    case 0x54:
        return 0x4B; // keypad divide
    case 0x55:
        return 0x43; // keypad multiply
    case 0x56:
        return 0x4E; // keypad minus
    case 0x57:
        return 0x45; // keypad plus
    case 0x58:
        return 0x4C; // keypad enter
    case 0x59:
        return 0x53; // keypad 1
    case 0x5A:
        return 0x54; // keypad 2
    case 0x5B:
        return 0x55; // keypad 3
    case 0x5C:
        return 0x56; // keypad 4
    case 0x5D:
        return 0x57; // keypad 5
    case 0x5E:
        return 0x58; // keypad 6
    case 0x5F:
        return 0x59; // keypad 7
    case 0x60:
        return 0x5B; // keypad 8
    case 0x61:
        return 0x5C; // keypad 9
    case 0x62:
        return 0x52; // keypad 0
    case 0x63:
        return 0x41; // keypad period
    case 0x67:
        return 0x51; // keypad equal

    case 0x68:
        return 0x69; // F13
    case 0x69:
        return 0x6B; // F14
    case 0x6A:
        return 0x71; // F15
    case 0x6B:
        return 0x6A; // F16
    case 0x6C:
        return 0x40; // F17
    case 0x6D:
        return 0x4F; // F18
    case 0x6E:
        return 0x50; // F19
    case 0x6F:
        return 0x5A; // F20

    case 0x75:
        return 0x72; // help

    case 0xE0:
        return 0x3B; // left control
    case 0xE1:
        return 0x38; // left shift
    case 0xE2:
        return 0x3A; // left option
    case 0xE3:
        return 0x37; // left command
    case 0xE4:
        return 0x3E; // right control
    case 0xE5:
        return 0x3C; // right shift
    case 0xE6:
        return 0x3D; // right option
    case 0xE7:
        return 0x36; // right command

    default:
        return -1;
    }
}

static bool point_in_displays(const struct ws_rect *displays, size_t count, double x, double y,
                              size_t *index)
{
    for (size_t i = 0; i < count; i++) {
        if (!ws_rect_empty(displays[i]) && ws_rect_contains(displays[i], x, y)) {
            if (index != NULL)
                *index = i;
            return true;
        }
    }
    return false;
}

// Where a move along one axis ends that would leave `origin` to `origin + size`.
static double clamp_to(double value, double from, int32_t origin, int32_t size)
{
    const double low = (double)origin;
    const double high = (double)origin + (double)size - 1.0;
    if (value < low)
        return low;
    if (value <= high)
        return value;
    return from > high && from < high + 1.0 ? from : high; // not back to the point's start
}

bool ws_mouse_move(struct ws_mouse *mouse, double delta_x, double delta_y, uint64_t time_ns,
                   uint32_t modifiers, const struct ws_rect *displays, size_t count,
                   struct ws_input *out)
{
    if (mouse == NULL || out == NULL || displays == NULL || count == 0 || !isfinite(delta_x) ||
        !isfinite(delta_y) || (delta_x == 0 && delta_y == 0))
        return false;
    double x = mouse->x;
    double y = mouse->y;
    size_t current = 0;
    if (!point_in_displays(displays, count, x, y, &current)) {
        if (ws_rect_empty(displays[0]))
            return false;
        x = clamp_to(x, x, displays[0].x, displays[0].width);
        y = clamp_to(y, y, displays[0].y, displays[0].height);
    }
    double to_x = x + delta_x;
    double to_y = y + delta_y;
    if (!point_in_displays(displays, count, to_x, to_y, NULL)) {
        to_x = clamp_to(to_x, x, displays[current].x, displays[current].width);
        to_y = clamp_to(to_y, y, displays[current].y, displays[current].height);
    }
    mouse->x = to_x;
    mouse->y = to_y;
    *out = (struct ws_input){.type = WS_INPUT_POINTER,
                             .modifiers = modifiers,
                             .time_ns = time_ns,
                             .x = to_x,
                             .y = to_y,
                             .delta_x = delta_x,
                             .delta_y = delta_y};
    return true;
}

#define PLACE_LOST (3.0 / 32767.0) // at most, where it was rounded down

// The point at `place` of an axis from `origin` to `origin + size`.
static double place_to(double place, int32_t origin, int32_t size)
{
    const double high = (double)size - 1.0;
    const double to = (place + PLACE_LOST) * (double)size;
    return (double)origin + (to < 0 ? 0 : to > high ? high : to);
}

bool ws_mouse_place(struct ws_mouse *mouse, double place_x, double place_y, uint64_t time_ns,
                    uint32_t modifiers, const struct ws_rect *displays, size_t count,
                    struct ws_input *out)
{
    if (mouse == NULL || out == NULL || displays == NULL || count == 0 ||
        ws_rect_empty(displays[0]) || !isfinite(place_x) || !isfinite(place_y))
        return false;
    const double x = place_to(place_x, displays[0].x, displays[0].width);
    const double y = place_to(place_y, displays[0].y, displays[0].height);
    if (x == mouse->x && y == mouse->y)
        return false;
    *out = (struct ws_input){.type = WS_INPUT_POINTER,
                             .modifiers = modifiers,
                             .time_ns = time_ns,
                             .x = x,
                             .y = y,
                             .delta_x = x - mouse->x,
                             .delta_y = y - mouse->y};
    mouse->x = x;
    mouse->y = y;
    return true;
}

bool ws_mouse_buttons(struct ws_mouse *mouse, struct ws_mouse_device *device, uint32_t buttons,
                      uint64_t time_ns, uint32_t modifiers, struct ws_input *out)
{
    if (mouse == NULL || device == NULL || out == NULL)
        return false;
    for (unsigned b = 0; b < 32; b++) {
        const uint32_t bit = UINT32_C(1) << b;
        const bool down = (buttons & bit) != 0;
        uint16_t *holders = &mouse->holders[b];
        if (((device->buttons ^ buttons) & bit) == 0 || (down && *holders == UINT16_MAX))
            continue;
        device->buttons ^= bit;
        *holders = (uint16_t)(down ? *holders + 1 : *holders - 1);
        if (*holders != (down ? 1 : 0))
            continue;
        mouse->buttons ^= bit;
        *out = (struct ws_input){.type = WS_INPUT_BUTTON,
                                 .button = (uint16_t)b,
                                 .down = down,
                                 .modifiers = modifiers,
                                 .time_ns = time_ns,
                                 .pressure = down ? 1.0f : 0.0f};
        return true;
    }
    return false;
}

size_t ws_mouse_report(struct ws_mouse *mouse, struct ws_mouse_device *device,
                       const uint8_t *report, size_t length, uint64_t time_ns, uint32_t modifiers,
                       const struct ws_rect *displays, size_t count,
                       struct ws_input out[WS_HID_INPUTS_MAX])
{
    if (mouse == NULL || device == NULL || report == NULL || out == NULL || length < 3)
        return 0;
    size_t n = ws_mouse_move(mouse, (int8_t)report[1], (int8_t)report[2], time_ns, modifiers,
                             displays, count, out);
    while (ws_mouse_buttons(mouse, device, report[0] & 0x07u, time_ns, modifiers, &out[n]))
        n++;
    if (length >= 4 && report[3] != 0)
        out[n++] = (struct ws_input){.type = WS_INPUT_SCROLL,
                                     .modifiers = modifiers,
                                     .time_ns = time_ns,
                                     .delta_y = (int8_t)report[3]};
    return n;
}

uint32_t ws_keyboard_modifiers(const struct ws_keyboard *keyboard)
{
    if (keyboard == NULL)
        return 0;
    static const uint32_t flags[4] = {WS_MOD_CONTROL, WS_MOD_SHIFT, WS_MOD_OPTION, WS_MOD_COMMAND};
    uint32_t modifiers = keyboard->caps_lock ? WS_MOD_CAPS_LOCK : 0;
    for (unsigned i = 0; i < 8; i++) { // four on the left, and the same on the right
        if (keyboard->holders[WS_HID_FIRST_MODIFIER + i] != 0)
            modifiers |= flags[i % 4];
    }
    return modifiers;
}
