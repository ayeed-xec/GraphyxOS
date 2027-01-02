/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

// From a key code and modifiers to the UTF-16 an event carries (ADR-996). The window server
// sends key codes; NSEvent's `characters` and `charactersIgnoringModifiers` are made here.
// A layout is a constant table, generated when AppKit is built from Unicode CLDR's keyboard
// data (`keyboards/osx`) by `tools/keylayout_gen.c`. Pure functions over constant data: no
// global state, no allocation, no system header beyond C11's (ADR-1004).

#ifndef APPKIT_CORE_KEYLAYOUT_H
#define APPKIT_CORE_KEYLAYOUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Modifiers have the values of NSEventModifierFlags, which the window server's equal. Only
// these five choose a layer; every other bit is ignored. The server does not tell left from
// right, so CLDR's left and right forms (`ctrlL`, `optR`) count as the plain modifier.
enum key_modifier {
    KEY_MOD_CAPS_LOCK = 1u << 16,
    KEY_MOD_SHIFT = 1u << 17,
    KEY_MOD_CONTROL = 1u << 18,
    KEY_MOD_OPTION = 1u << 19,
    KEY_MOD_COMMAND = 1u << 20,
    KEY_MOD_LAYER_MASK = 0x1fu << 16,
};

#define KEY_LAYOUT_KEYS 128u      // key codes 0 to 127; a larger one gives nothing
#define KEY_LAYOUT_OUTPUT_MAX 8u  // UTF-16 units one key or one transform can give
#define KEY_LAYOUT_PENDING_MAX 4u // UTF-16 units of a dead key that waits

// One `modifiers` alternative of a CLDR keyMap: the layer is chosen when
// (modifiers & KEY_MOD_LAYER_MASK & ~optional) == required. `required & optional` is 0.
struct key_layer_rule {
    uint32_t required;
    uint32_t optional;
};

// What one key gives in one layer: `length` units at `text + offset`; length 0 is no
// character. `dead` is true when the output begins a transform and CLDR's map does not say
// transform="no": the key then gives nothing by itself and waits for the next key.
struct key_output {
    uint32_t offset;
    uint8_t length; // at most KEY_LAYOUT_OUTPUT_MAX
    bool dead;
};

struct key_layer {
    uint16_t rule_first; // into `rules`
    uint16_t rule_count; // at least 1
    struct key_output keys[KEY_LAYOUT_KEYS];
};

// A CLDR simple transform: the waiting units followed by the next key's, and what they
// become. Sorted by `from` as UTF-16 code units, shorter first when one is a prefix, so
// the search is a binary one. from_length is 2 to KEY_LAYOUT_PENDING_MAX + KEY_LAYOUT_OUTPUT_MAX.
struct key_transform {
    uint32_t from_offset;
    uint32_t to_offset;
    uint8_t from_length;
    uint8_t to_length; // 1 to KEY_LAYOUT_OUTPUT_MAX
};

struct key_layout {
    const char *locale; // CLDR's id, "en-t-k0-osx"
    const struct key_layer_rule *rules;
    const struct key_layer *layers; // in CLDR's order; the first whose rule matches is used
    const struct key_transform *transforms;
    const uint16_t *text;
    uint32_t text_length;
    uint16_t rule_count;
    uint16_t layer_count; // at least 1; layer 0 is the one without modifiers
    uint32_t transform_count;
};

// What is not in a layout because it is the same in all of them: Return, Tab, Delete,
// Escape, the arrows, function keys and the like. The key codes are the public virtual key
// codes and the characters the public constants of NSEvent and NSText (0x0D for Return,
// 0x19 for Shift-Tab, 0x7F for Delete, 0x03 for the keypad's Enter, 0xF700 and up for the
// function keys). The keypad's digits and signs are here too. Modifiers change none of
// them but Tab, which Shift makes 0x19; what Control does to them on macOS is not measured.
// Gives the number of units written to `out` (room for KEY_LAYOUT_OUTPUT_MAX), or 0 when
// the key code is not such a key.
size_t key_layout_fixed(uint16_t key_code, uint32_t modifiers, uint16_t *out);

// A dead key that waits. All zero is "nothing waits".
struct key_state {
    uint16_t pending[KEY_LAYOUT_PENDING_MAX];
    uint8_t pending_length;
};

// The characters of one key press. Returns the number of UTF-16 units written to `out`,
// which has room for KEY_LAYOUT_PENDING_MAX + KEY_LAYOUT_OUTPUT_MAX.
//  - A key of key_layout_fixed gives that, in every layout.
//  - Else the layer is the first whose rule matches the modifiers. When none matches,
//    Command is taken out and the search repeated, then Control, then Option, then layer 0
//    is used; a modifier once taken out stays out. (What macOS does for a combination its
//    layout does not name is not measured.)
//  - `state` NULL: dead keys give their own character and nothing waits, as
//    `charactersIgnoringModifiers` needs.
//  - `state` given and nothing waits: a dead output is stored in the state and 0 is
//    returned; any other output is returned.
//  - `state` given and something waits: when a transform's `from` is the waiting units
//    followed by this key's output, its `to` is returned; else the waiting units followed by
//    the output are returned. In both cases nothing waits afterwards, also when this key was
//    a dead key itself. A key that gives no character leaves the state as it is and
//    returns 0. A fixed key first gives up what waits: the waiting units, then its own.
size_t key_layout_translate(const struct key_layout *layout, uint16_t key_code, uint32_t modifiers,
                            struct key_state *state, uint16_t *out);

// The layer index that key_layout_translate would use for these modifiers.
uint16_t key_layout_layer(const struct key_layout *layout, uint32_t modifiers);

// Checks a table that did not come from the generator, or did: no pointer that is used is
// NULL; every offset and length is inside `text` and inside the range its field's comment
// gives; rules are inside `rules`, have `required & optional` 0 and no bit outside
// KEY_MOD_LAYER_MASK; layer 0 has a rule that requires nothing; a dead output has 1 to
// KEY_LAYOUT_PENDING_MAX units; transforms are sorted and unique. key_layout_translate may
// be given only a layout that passes.
bool key_layout_valid(const struct key_layout *layout);

#endif
