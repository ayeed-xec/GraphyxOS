/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "keylayout.h"

// The keys every layout shares, by public virtual key code; 0 is "not such a key". The
// values are the public constants of NSText and NSEvent. Keys whose character no public
// document fixes (the JIS keys, the keypad's comma) are left to the layout.
static const uint16_t fixed_character[KEY_LAYOUT_KEYS] = {
    [0x24] = 0x000D, // Return
    [0x30] = 0x0009, // Tab
    [0x33] = 0x007F, // Delete
    [0x35] = 0x001B, // Escape
    [0x41] = '.',    // the keypad
    [0x43] = '*',    [0x45] = '+',
    [0x47] = 0xF739, // Clear, as NSClearLineFunctionKey; not measured on a Mac
    [0x4B] = '/',
    [0x4C] = 0x0003, // Enter
    [0x4E] = '-',    [0x51] = '=',    [0x52] = '0',    [0x53] = '1',    [0x54] = '2',
    [0x55] = '3',    [0x56] = '4',    [0x57] = '5',    [0x58] = '6',    [0x59] = '7',
    [0x5B] = '8',    [0x5C] = '9',
    [0x7A] = 0xF704, // F1 to F20, whose key codes follow no order
    [0x78] = 0xF705, [0x63] = 0xF706, [0x76] = 0xF707, [0x60] = 0xF708, [0x61] = 0xF709,
    [0x62] = 0xF70A, [0x64] = 0xF70B, [0x65] = 0xF70C, [0x6D] = 0xF70D, [0x67] = 0xF70E,
    [0x6F] = 0xF70F, [0x69] = 0xF710, [0x6B] = 0xF711, [0x71] = 0xF712, [0x6A] = 0xF713,
    [0x40] = 0xF714, [0x4F] = 0xF715, [0x50] = 0xF716, [0x5A] = 0xF717,
    [0x72] = 0xF746, // Help, where other keyboards have Insert
    [0x73] = 0xF729, // Home
    [0x74] = 0xF72C, // Page Up
    [0x75] = 0xF728, // forward Delete
    [0x77] = 0xF72B, // End
    [0x79] = 0xF72D, // Page Down
    [0x7B] = 0xF702, // Left
    [0x7C] = 0xF703, // Right
    [0x7D] = 0xF701, // Down
    [0x7E] = 0xF700, // Up
};

size_t key_layout_fixed(uint16_t key_code, uint32_t modifiers, uint16_t *out)
{
    if (key_code >= KEY_LAYOUT_KEYS || fixed_character[key_code] == 0)
        return 0;
    uint16_t character = fixed_character[key_code];
    if (key_code == 0x30 && (modifiers & (uint32_t)KEY_MOD_SHIFT) != 0)
        character = 0x0019; // NSBackTabCharacter
    out[0] = character;
    return 1;
}

static int find_layer(const struct key_layout *layout, uint32_t modifiers)
{
    for (uint16_t i = 0; i < layout->layer_count; i++) {
        const struct key_layer *layer = &layout->layers[i];
        for (uint16_t r = 0; r < layer->rule_count; r++) {
            const struct key_layer_rule *rule = &layout->rules[layer->rule_first + r];
            if ((modifiers & ~rule->optional) == rule->required)
                return i;
        }
    }
    return -1;
}

uint16_t key_layout_layer(const struct key_layout *layout, uint32_t modifiers)
{
    // Each step keeps what the earlier ones took out: a combination no layer names is
    // read as the nearest one without the modifiers that make shortcuts, in that order.
    static const uint32_t taken_out[] = {0, (uint32_t)KEY_MOD_COMMAND, (uint32_t)KEY_MOD_CONTROL,
                                         (uint32_t)KEY_MOD_OPTION};
    uint32_t left = modifiers & (uint32_t)KEY_MOD_LAYER_MASK;

    for (size_t i = 0; i < sizeof taken_out / sizeof taken_out[0]; i++) {
        left &= ~taken_out[i];
        int found = find_layer(layout, left);
        if (found >= 0)
            return (uint16_t)found;
    }
    return 0;
}

// Orders as the table is sorted: by code unit, and a prefix before what it begins.
static int compare_units(const uint16_t *a, size_t a_length, const uint16_t *b, size_t b_length)
{
    size_t common = a_length < b_length ? a_length : b_length;
    for (size_t i = 0; i < common; i++) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    }
    if (a_length == b_length)
        return 0;
    return a_length < b_length ? -1 : 1;
}

static const struct key_transform *find_transform(const struct key_layout *layout,
                                                  const uint16_t *from, size_t from_length)
{
    uint32_t low = 0, high = layout->transform_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        const struct key_transform *transform = &layout->transforms[middle];
        int order = compare_units(layout->text + transform->from_offset, transform->from_length,
                                  from, from_length);
        if (order == 0)
            return transform;
        if (order < 0)
            low = middle + 1;
        else
            high = middle;
    }
    return NULL;
}

// Moves what waits to `out` and leaves nothing waiting. Gives the number of units.
static size_t take_pending(struct key_state *state, uint16_t *out)
{
    size_t length = 0;
    if (state != NULL) {
        // A state is the caller's memory; a length it could not have got from here must
        // not carry the copy past the array.
        length = state->pending_length <= KEY_LAYOUT_PENDING_MAX ? state->pending_length
                                                                 : KEY_LAYOUT_PENDING_MAX;
        for (size_t i = 0; i < length; i++) {
            out[i] = state->pending[i];
            state->pending[i] = 0;
        }
        state->pending_length = 0;
    }
    return length;
}

size_t key_layout_translate(const struct key_layout *layout, uint16_t key_code, uint32_t modifiers,
                            struct key_state *state, uint16_t *out)
{
    uint16_t fixed[KEY_LAYOUT_OUTPUT_MAX];
    size_t fixed_length = key_layout_fixed(key_code, modifiers, fixed);
    if (fixed_length != 0) {
        size_t length = take_pending(state, out);
        for (size_t i = 0; i < fixed_length; i++)
            out[length++] = fixed[i];
        return length;
    }
    if (key_code >= KEY_LAYOUT_KEYS)
        return 0;

    const struct key_layer *layer = &layout->layers[key_layout_layer(layout, modifiers)];
    const struct key_output *output = &layer->keys[key_code];
    const uint16_t *units = layout->text + output->offset;
    if (output->length == 0)
        return 0;

    if (state != NULL && state->pending_length == 0 && output->dead) {
        for (size_t i = 0; i < output->length; i++)
            state->pending[i] = units[i];
        state->pending_length = output->length;
        return 0;
    }

    // Put together apart from `out`, which gets only the units that are returned.
    uint16_t sequence[KEY_LAYOUT_PENDING_MAX + KEY_LAYOUT_OUTPUT_MAX];
    size_t length = take_pending(state, sequence);
    size_t waited = length;
    for (size_t i = 0; i < output->length; i++)
        sequence[length++] = units[i];

    const uint16_t *result = sequence;
    if (waited != 0) {
        const struct key_transform *transform = find_transform(layout, sequence, length);
        if (transform != NULL) {
            result = layout->text + transform->to_offset;
            length = transform->to_length;
        }
    }
    for (size_t i = 0; i < length; i++)
        out[i] = result[i];
    return length;
}

static bool inside_text(const struct key_layout *layout, uint32_t offset, uint32_t length)
{
    // In this order the test cannot overflow, whatever the offset.
    return offset <= layout->text_length && length <= layout->text_length - offset;
}

static bool layers_valid(const struct key_layout *layout)
{
    bool base = false;

    for (uint16_t r = 0; r < layout->rule_count; r++) {
        const struct key_layer_rule *rule = &layout->rules[r];
        if ((rule->required & rule->optional) != 0)
            return false;
        // A bit outside the five could never be matched, or would hide a modifier that
        // is not one.
        if (((rule->required | rule->optional) & ~(uint32_t)KEY_MOD_LAYER_MASK) != 0)
            return false;
    }
    for (uint16_t i = 0; i < layout->layer_count; i++) {
        const struct key_layer *layer = &layout->layers[i];
        if (layer->rule_count == 0 || layer->rule_first > layout->rule_count ||
            layer->rule_count > layout->rule_count - layer->rule_first)
            return false;
        for (uint16_t r = 0; i == 0 && r < layer->rule_count; r++)
            base = base || layout->rules[layer->rule_first + r].required == 0;
        for (size_t k = 0; k < KEY_LAYOUT_KEYS; k++) {
            const struct key_output *output = &layer->keys[k];
            if (output->length > KEY_LAYOUT_OUTPUT_MAX ||
                !inside_text(layout, output->offset, output->length))
                return false;
            // What waits must fit a key_state.
            if (output->dead && (output->length == 0 || output->length > KEY_LAYOUT_PENDING_MAX))
                return false;
        }
    }
    return base;
}

static bool transforms_valid(const struct key_layout *layout)
{
    for (uint32_t i = 0; i < layout->transform_count; i++) {
        const struct key_transform *transform = &layout->transforms[i];
        if (transform->from_length < 2 ||
            transform->from_length > KEY_LAYOUT_PENDING_MAX + KEY_LAYOUT_OUTPUT_MAX ||
            transform->to_length < 1 || transform->to_length > KEY_LAYOUT_OUTPUT_MAX ||
            !inside_text(layout, transform->from_offset, transform->from_length) ||
            !inside_text(layout, transform->to_offset, transform->to_length))
            return false;
        if (i == 0)
            continue;
        const struct key_transform *before = &layout->transforms[i - 1];
        if (compare_units(layout->text + before->from_offset, before->from_length,
                          layout->text + transform->from_offset, transform->from_length) >= 0)
            return false;
    }
    return true;
}

bool key_layout_valid(const struct key_layout *layout)
{
    if (layout == NULL || layout->locale == NULL || layout->layers == NULL ||
        layout->rules == NULL || layout->layer_count == 0)
        return false;
    if (layout->text == NULL && layout->text_length != 0)
        return false;
    if (layout->transforms == NULL && layout->transform_count != 0)
        return false;
    return layers_valid(layout) && transforms_valid(layout);
}
