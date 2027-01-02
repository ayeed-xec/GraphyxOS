// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Turns what keyboards and mice say into router input. Of each there may be several, which act as
// one: a key, a modifier or a button is down from the first device that holds it to the last that
// lets go. (A choice: what macOS makes of two devices that hold the same key is not known.) The key
// usages are those of the public "HID Usage Tables", page 7; the reports are those of the boot
// keyboard and mouse in the public "Device Class Definition for HID 1.11", appendix B.

#ifndef WS_HID_H
#define WS_HID_H

#include "ws_router.h"

#define WS_HID_INPUTS_MAX 20u // six keys up, eight modifiers, six keys down

// What one device holds. All 0 for a new one.
struct ws_keyboard_device {
    uint64_t held[4]; // a bit for each usage
};

struct ws_mouse_device {
    uint32_t buttons;
};

// All keyboards together.
struct ws_keyboard {
    uint16_t holders[256];    // for each usage the devices that hold it
    bool caps_lock;           // switched by each press of the key
    uint64_t repeat_delay_ns; // from a key-down to its first repeat
    uint64_t repeat_ns;       // between repeats
    uint8_t repeat_usage;     // the last key that went down and is still held
    bool repeating;
    uint64_t repeat_at;
};

// 0 for a time means the default: 500 ms and 84 ms, seen on one Mac with the settings its
// owner had (Docs/spec/windowserver.md, claim 47).
void ws_keyboard_init(struct ws_keyboard *keyboard, uint64_t repeat_delay_ns, uint64_t repeat_ns);

// One key of page 7 on one device. true: *out is the input it makes, with the modifiers after it
// and `down` saying what the key did. false: it makes none, for the device holds it already or not
// any more, another device holds it too, or it has no virtual key code.
//   - 0xE0 to 0xE7 make a MODIFIERS input. So does caps lock (0x39): its press switches caps_lock;
//     its release makes none.
//   - WS_MOD_KEYPAD and WS_MOD_FUNCTION are only in the inputs of such keys themselves,
//     repeats included, never in ws_keyboard_modifiers.
//   - The last key that went down repeats. Modifiers and keys without a code do not touch the
//     repeat. Letting go of the repeating key ends it; no other held key takes over.
bool ws_keyboard_key(struct ws_keyboard *keyboard, struct ws_keyboard_device *device, uint8_t usage,
                     bool down, uint64_t time_ns, struct ws_input *out);

// For a device that is gone: lets go of what it holds, keys first and then modifiers, one input a
// call. false: nothing is left, and no input was made.
bool ws_keyboard_release(struct ws_keyboard *keyboard, struct ws_keyboard_device *device,
                         uint64_t time_ns, struct ws_input *out);

// One 8-byte report. Writes the inputs in this order: keys that went up, modifiers that
// changed (one input each, in bit order, then caps lock), keys that went down. Returns how
// many.
//   - A report shorter than 8 bytes, or with usage 1 (too many keys) anywhere in the array,
//     makes none and changes nothing. Usages 0, 2 and 3 are left out, and so are ones with no
//     virtual key code and 0xE0 to 0xE7 in the array. A usage given twice counts once.
size_t ws_keyboard_report(struct ws_keyboard *keyboard, struct ws_keyboard_device *device,
                          const uint8_t *report, size_t length, uint64_t time_ns,
                          struct ws_input out[WS_HID_INPUTS_MAX]);

// The repeat that is due, if one is, with time_ns = now. The next is due repeat_ns after this
// one was due, or after `now` when that has already passed, so a pause makes no burst.
bool ws_keyboard_repeat(struct ws_keyboard *keyboard, uint64_t now, struct ws_input *out);
uint64_t ws_keyboard_wake_time(const struct ws_keyboard *keyboard); // 0 when none is due

// The virtual key code for a usage of page 7, or -1.
int32_t ws_key_code(uint8_t usage);

// The pointer, which all mice and tablets move.
struct ws_mouse {
    double x; // global points
    double y;
    uint32_t buttons; // that any device holds
    uint16_t holders[32];
};

// One count is one point; there is no acceleration yet. Parts of a point are kept. true: *out is
// the move, with the device's own deltas, also when the pointer could not move. false: both are 0
// or not finite, or there are no displays, and the place stays.
//   - A move that would leave all displays stops at the edge of the one it was on, each axis by
//     itself. The last place on a display is x + width - 1, y + height - 1, or the part of that
//     point where the pointer already was.
//   - A pointer on no display is first put at the nearest place of the first one.
bool ws_mouse_move(struct ws_mouse *mouse, double delta_x, double delta_y, uint64_t time_ns,
                   uint32_t modifiers, const struct ws_rect *displays, size_t count,
                   struct ws_input *out);

// A place from a tablet or a touch screen: 0 is the left or top edge of the first display, which is
// the main one, and 1 the right or bottom edge. true: *out is the move to there, with the way from
// where the pointer was as its deltas. false: it is there already, a number is not finite, or there
// is no display.
//   - On its way a place is rounded down to a 32767th, by the device and twice by the kernel. This
//     makes it good, or a device that means one point of the display would get the one before.
bool ws_mouse_place(struct ws_mouse *mouse, double place_x, double place_y, uint64_t time_ns,
                    uint32_t modifiers, const struct ws_rect *displays, size_t count,
                    struct ws_input *out);

// The buttons that a device holds now, a bit each. Makes the input for the lowest that changed, one
// a call. false: no more changed. A device that is gone holds none. Pressure is 1 for a down, else
// 0.
bool ws_mouse_buttons(struct ws_mouse *mouse, struct ws_mouse_device *device, uint32_t buttons,
                      uint64_t time_ns, uint32_t modifiers, struct ws_input *out);

// One report of 3 bytes or more: buttons, x, y, and the wheel when there is a fourth; a shorter
// one makes nothing. Writes the move, then buttons that changed, then the wheel. `modifiers` is the
// keyboard's state.
//   - Bits 0 to 2 are buttons 0 to 2; the others are ignored.
//   - The wheel is delta_y of a SCROLL, one a count, positive away from the user.
size_t ws_mouse_report(struct ws_mouse *mouse, struct ws_mouse_device *device,
                       const uint8_t *report, size_t length, uint64_t time_ns, uint32_t modifiers,
                       const struct ws_rect *displays, size_t count,
                       struct ws_input out[WS_HID_INPUTS_MAX]);

uint32_t ws_keyboard_modifiers(const struct ws_keyboard *keyboard); // enum ws_modifier

#endif
