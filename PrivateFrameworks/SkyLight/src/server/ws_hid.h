// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Turns the reports of a USB HID boot keyboard and boot mouse into router input. The
// report layouts are those of the public "Device Class Definition for HID 1.11",
// appendix B; the key usages are those of the public "HID Usage Tables", page 7.

#ifndef WS_HID_H
#define WS_HID_H

#include "ws_router.h"

#define WS_HID_INPUTS_MAX 20u // six keys up, eight modifiers, six keys down

struct ws_keyboard {
    uint8_t held[6];
    uint8_t modifier_keys;    // the first byte of the last report
    bool caps_lock;           // switched by each press of the key
    uint64_t repeat_delay_ns; // from a key-down to its first repeat
    uint64_t repeat_ns;       // between repeats
    uint16_t repeat_key;      // the last key that went down and is still held
    bool repeating;
    uint64_t repeat_at;
};

// 0 for a time means the default: 500 ms and 84 ms, seen on one Mac with the settings its
// owner had (Docs/spec/windowserver.md, claim 47).
void ws_keyboard_init(struct ws_keyboard *keyboard, uint64_t repeat_delay_ns, uint64_t repeat_ns);

// One 8-byte report. Writes the inputs in this order: keys that went up, modifiers that
// changed (one input each, in bit order, then caps lock), keys that went down. Returns how
// many. Each has the modifiers after itself, with `down` saying what that key did.
//   - A report shorter than 8 bytes, or with usage 1 (too many keys) anywhere in the array,
//     makes none and changes nothing. Usages 0, 2 and 3 are left out, and so are ones with no
//     virtual key code and 0xE0 to 0xE7 in the array. A usage given twice counts once.
//   - Caps lock (usage 0x39) comes in the array but is a modifier: its press switches
//     caps_lock and makes one MODIFIERS input with key code 57; its release makes none.
//   - WS_MOD_KEYPAD and WS_MOD_FUNCTION are only in the inputs of such keys themselves,
//     repeats included, never in ws_keyboard_modifiers.
//   - Of several keys that go down at once the last one repeats. Modifiers and keys without a
//     code do not touch the repeat. Letting go of the repeating key ends it; no other held
//     key takes over.
size_t ws_keyboard_report(struct ws_keyboard *keyboard, const uint8_t *report, size_t length,
                          uint64_t time_ns, struct ws_input out[WS_HID_INPUTS_MAX]);

// The repeat that is due, if one is, with time_ns = now. The next is due repeat_ns after this
// one was due, or after `now` when that has already passed, so a pause makes no burst.
bool ws_keyboard_repeat(struct ws_keyboard *keyboard, uint64_t now, struct ws_input *out);
uint64_t ws_keyboard_wake_time(const struct ws_keyboard *keyboard); // 0 when none is due

// The virtual key code for a usage of page 7, or -1.
int32_t ws_key_code(uint8_t usage);

struct ws_mouse {
    double x; // global points
    double y;
    uint8_t buttons;
};

// One report of 3 bytes or more: buttons, x, y, and the wheel when there is a fourth; a shorter
// one makes nothing. One count is one point; there is no acceleration yet. Writes the move,
// then buttons that changed, lowest first, then the wheel. `modifiers` is the keyboard's state.
//   - A move is made when x or y is not 0, with the report's own deltas, also when the pointer
//     could not move. A move that would leave all displays stops at the edge of the one it was
//     on, each axis by itself; the last place on a display is x + width - 1, y + height - 1.
//   - A pointer on no display is first put at the nearest place of the first one. With no
//     displays there is no move, and the place stays.
//   - Bits 0 to 2 are buttons 0 to 2; the others are ignored. Pressure is 1 for a down, else 0.
//   - The wheel is delta_y of a SCROLL, one a count, positive away from the user.
size_t ws_mouse_report(struct ws_mouse *mouse, const uint8_t *report, size_t length,
                       uint64_t time_ns, uint32_t modifiers, const struct ws_rect *displays,
                       size_t count, struct ws_input out[WS_HID_INPUTS_MAX]);

uint32_t ws_keyboard_modifiers(const struct ws_keyboard *keyboard); // enum ws_modifier

#endif
