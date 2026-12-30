// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_hid.h"

#include <string.h>

#define WS_HID_REPORT_SIZE 8u
#define WS_HID_DEFAULT_DELAY_NS UINT64_C(500000000)
#define WS_HID_DEFAULT_REPEAT_NS UINT64_C(84000000)
#define WS_HID_CAPS_LOCK_USAGE 0x39u
#define WS_HID_TOO_MANY_KEYS 1u

static uint64_t sat_add(uint64_t a, uint64_t b)
{
    if (a > UINT64_MAX - b)
        return UINT64_MAX;
    return a + b;
}

static uint32_t modifiers_from(uint8_t byte, bool caps_lock)
{
    uint32_t modifiers = 0;

    if ((byte & 0x11u) != 0)
        modifiers |= WS_MOD_CONTROL;
    if ((byte & 0x22u) != 0)
        modifiers |= WS_MOD_SHIFT;
    if ((byte & 0x44u) != 0)
        modifiers |= WS_MOD_OPTION;
    if ((byte & 0x88u) != 0)
        modifiers |= WS_MOD_COMMAND;
    if (caps_lock)
        modifiers |= WS_MOD_CAPS_LOCK;
    return modifiers;
}

static uint16_t modifier_key_code(unsigned bit)
{
    switch (bit) {
    case 0:
        return 0x3B; // left control
    case 1:
        return 0x38; // left shift
    case 2:
        return 0x3A; // left option
    case 3:
        return 0x37; // left command
    case 4:
        return 0x3E; // right control
    case 5:
        return 0x3C; // right shift
    case 6:
        return 0x3D; // right option
    default:
        return 0x36; // right command
    }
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

static uint8_t usage_for_key_code(uint16_t key_code)
{
    for (unsigned usage = 0x04u; usage <= 0xE7u; usage++) {
        if (ws_key_code((uint8_t)usage) == (int32_t)key_code)
            return (uint8_t)usage;
    }
    return 0;
}

static bool held_contains(const uint8_t held[6], uint8_t usage)
{
    for (size_t i = 0; i < 6; i++) {
        if (held[i] == usage)
            return true;
    }
    return false;
}

void ws_keyboard_init(struct ws_keyboard *keyboard, uint64_t repeat_delay_ns, uint64_t repeat_ns)
{
    if (keyboard == NULL)
        return;
    memset(keyboard, 0, sizeof *keyboard);
    keyboard->repeat_delay_ns = repeat_delay_ns != 0 ? repeat_delay_ns : WS_HID_DEFAULT_DELAY_NS;
    keyboard->repeat_ns = repeat_ns != 0 ? repeat_ns : WS_HID_DEFAULT_REPEAT_NS;
}

size_t ws_keyboard_report(struct ws_keyboard *keyboard, const uint8_t *report, size_t length,
                          uint64_t time_ns, struct ws_input out[WS_HID_INPUTS_MAX])
{
    if (keyboard == NULL || report == NULL || out == NULL || length < WS_HID_REPORT_SIZE)
        return 0;

    for (size_t i = 0; i < 6; i++) {
        if (report[2 + i] == WS_HID_TOO_MANY_KEYS)
            return 0;
    }

    uint8_t next[6] = {0};
    size_t next_count = 0;
    for (size_t i = 0; i < 6; i++) {
        uint8_t usage = report[2 + i];
        if (usage == 0 || usage == 2 || usage == 3)
            continue;
        if (usage >= 0xE0 && usage <= 0xE7)
            continue;
        if (ws_key_code(usage) < 0)
            continue;
        bool duplicate = false;
        for (size_t j = 0; j < next_count; j++) {
            if (next[j] == usage)
                duplicate = true;
        }
        if (!duplicate && next_count < 6)
            next[next_count++] = usage;
    }

    uint8_t old_modifiers = keyboard->modifier_keys;
    uint8_t new_modifiers = report[0];
    uint32_t state = modifiers_from(old_modifiers, keyboard->caps_lock);
    size_t n = 0;

    // Keys that went up come first, while the modifiers are still the old ones.
    for (size_t i = 0; i < 6; i++) {
        uint8_t usage = keyboard->held[i];
        if (usage == 0 || usage == WS_HID_CAPS_LOCK_USAGE)
            continue;
        if (held_contains(next, usage))
            continue;
        int32_t code = ws_key_code(usage);
        struct ws_input *in = &out[n++];
        memset(in, 0, sizeof *in);
        in->type = WS_INPUT_KEY;
        in->key_code = (uint16_t)code;
        in->down = 0;
        in->modifiers = state | key_extra_modifiers(usage);
        in->time_ns = time_ns;
        if (keyboard->repeating && (uint16_t)code == keyboard->repeat_key) {
            keyboard->repeating = false;
            keyboard->repeat_key = 0;
        }
    }

    uint8_t running = old_modifiers;
    uint8_t changed = (uint8_t)(old_modifiers ^ new_modifiers);
    for (unsigned bit = 0; bit < 8; bit++) {
        uint8_t mask = (uint8_t)(1u << bit);
        if ((changed & mask) == 0)
            continue;
        running = (uint8_t)((running & (uint8_t)~mask) | (new_modifiers & mask));
        struct ws_input *in = &out[n++];
        memset(in, 0, sizeof *in);
        in->type = WS_INPUT_MODIFIERS;
        in->key_code = modifier_key_code(bit);
        in->down = (uint8_t)((new_modifiers & mask) != 0 ? 1 : 0);
        in->modifiers = modifiers_from(running, keyboard->caps_lock);
        in->time_ns = time_ns;
    }

    bool caps_before = held_contains(keyboard->held, WS_HID_CAPS_LOCK_USAGE);
    bool caps_after = held_contains(next, WS_HID_CAPS_LOCK_USAGE);
    if (caps_after && !caps_before) {
        keyboard->caps_lock = !keyboard->caps_lock;
        struct ws_input *in = &out[n++];
        memset(in, 0, sizeof *in);
        in->type = WS_INPUT_MODIFIERS;
        in->key_code = WS_HID_CAPS_LOCK_USAGE;
        in->down = 1;
        in->modifiers = modifiers_from(new_modifiers, keyboard->caps_lock);
        in->time_ns = time_ns;
    }

    uint32_t after = modifiers_from(new_modifiers, keyboard->caps_lock);
    for (size_t i = 0; i < next_count; i++) {
        uint8_t usage = next[i];
        if (usage == WS_HID_CAPS_LOCK_USAGE || held_contains(keyboard->held, usage))
            continue;
        int32_t code = ws_key_code(usage);
        struct ws_input *in = &out[n++];
        memset(in, 0, sizeof *in);
        in->type = WS_INPUT_KEY;
        in->key_code = (uint16_t)code;
        in->down = 1;
        in->modifiers = after | key_extra_modifiers(usage);
        in->time_ns = time_ns;
        keyboard->repeat_key = (uint16_t)code;
        keyboard->repeating = true;
        keyboard->repeat_at = sat_add(time_ns, keyboard->repeat_delay_ns);
    }

    memcpy(keyboard->held, next, sizeof next);
    keyboard->modifier_keys = new_modifiers;
    return n;
}

bool ws_keyboard_repeat(struct ws_keyboard *keyboard, uint64_t now, struct ws_input *out)
{
    if (keyboard == NULL || out == NULL || !keyboard->repeating || now < keyboard->repeat_at)
        return false;
    uint8_t usage = usage_for_key_code(keyboard->repeat_key);
    memset(out, 0, sizeof *out);
    out->type = WS_INPUT_KEY;
    out->key_code = keyboard->repeat_key;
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

static double clamp_to(double value, int32_t origin, int32_t size)
{
    double low = (double)origin;
    double high = (double)origin + (double)size - 1.0;
    if (value < low)
        return low;
    if (value > high)
        return high;
    return value;
}

size_t ws_mouse_report(struct ws_mouse *mouse, const uint8_t *report, size_t length,
                       uint64_t time_ns, uint32_t modifiers, const struct ws_rect *displays,
                       size_t count, struct ws_input out[WS_HID_INPUTS_MAX])
{
    if (mouse == NULL || report == NULL || out == NULL || length < 3)
        return 0;

    size_t n = 0;
    int32_t dx = (int8_t)report[1];
    int32_t dy = (int8_t)report[2];

    if ((dx != 0 || dy != 0) && count > 0 && displays != NULL) {
        double x = mouse->x;
        double y = mouse->y;
        size_t current = 0;
        bool can_move = false;

        if (point_in_displays(displays, count, x, y, &current)) {
            can_move = true;
        }
        else if (!ws_rect_empty(displays[0])) {
            current = 0;
            x = clamp_to(x, displays[0].x, displays[0].width);
            y = clamp_to(y, displays[0].y, displays[0].height);
            can_move = true;
        }

        if (can_move) {
            double target_x = x + (double)dx;
            double target_y = y + (double)dy;
            if (!point_in_displays(displays, count, target_x, target_y, NULL)) {
                const struct ws_rect *home = &displays[current];
                target_x = clamp_to(target_x, home->x, home->width);
                target_y = clamp_to(target_y, home->y, home->height);
            }
            struct ws_input *in = &out[n++];
            memset(in, 0, sizeof *in);
            in->type = WS_INPUT_POINTER;
            in->modifiers = modifiers;
            in->time_ns = time_ns;
            in->x = target_x;
            in->y = target_y;
            in->delta_x = (double)dx;
            in->delta_y = (double)dy;
            mouse->x = target_x;
            mouse->y = target_y;
        }
    }

    uint8_t old_buttons = (uint8_t)(mouse->buttons & 0x07u);
    uint8_t new_buttons = (uint8_t)(report[0] & 0x07u);
    for (unsigned b = 0; b < 3; b++) {
        uint8_t mask = (uint8_t)(1u << b);
        if (((old_buttons ^ new_buttons) & mask) == 0)
            continue;
        struct ws_input *in = &out[n++];
        memset(in, 0, sizeof *in);
        in->type = WS_INPUT_BUTTON;
        in->button = (uint16_t)b;
        in->down = (uint8_t)((new_buttons & mask) != 0 ? 1 : 0);
        in->modifiers = modifiers;
        in->time_ns = time_ns;
        in->pressure = in->down != 0 ? 1.0f : 0.0f;
    }
    mouse->buttons = new_buttons;

    if (length >= 4) {
        int32_t wheel = (int8_t)report[3];
        if (wheel != 0) {
            struct ws_input *in = &out[n++];
            memset(in, 0, sizeof *in);
            in->type = WS_INPUT_SCROLL;
            in->modifiers = modifiers;
            in->time_ns = time_ns;
            in->delta_y = (double)wheel;
        }
    }
    return n;
}

uint32_t ws_keyboard_modifiers(const struct ws_keyboard *keyboard)
{
    if (keyboard == NULL)
        return 0;
    return modifiers_from(keyboard->modifier_keys, keyboard->caps_lock);
}
