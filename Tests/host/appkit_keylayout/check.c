// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Expected values come from the rules in keylayout.h applied by hand to fixture/layout.xml
// and fixture/platform.xml, from the public virtual key codes and the public constants of
// NSEvent and NSText, never from what the implementation or the generator printed.

#include "keylayout.h"

#include <stdio.h>
#include <string.h>

extern const struct key_layout fixture_layout; // made by keylayout_gen from the fixture

static unsigned checks, failed;

static void check(int ok, const char *what, int line)
{
    checks++;
    if (!ok) {
        failed++;
        printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(condition) check((condition), #condition, __LINE__)

enum {
    CAPS = 1 << 16,
    SHIFT = 1 << 17,
    CTRL = 1 << 18,
    OPT = 1 << 19,
    CMD = 1 << 20,
};

// The fixture's key codes, as fixture/platform.xml places them.
enum {
    K_A = 0,       // C01
    K_S = 1,       // C02
    K_D = 2,       // C03
    K_F = 3,       // C04, which some layers leave out
    K_UNUSED = 10, // B00, a position no keyMap names
    K_B = 11,      // B05
    K_Q = 12,      // D01
    K_W = 13,      // D02
    K_E = 14,      // D03
    K_1 = 18,      // E01
    K_2 = 19,      // E02
    K_RETURN = 36, // C13 in the fixture, and a fixed key
    K_SPACE = 49,  // A03
    K_ACCENT = 50, // E00
};

#define SENTINEL 0xEEEE
#define ROOM (KEY_LAYOUT_PENDING_MAX + KEY_LAYOUT_OUTPUT_MAX)

// Whether the key gives exactly `want`, and nothing is written after it.
static int gives(const struct key_layout *layout, unsigned key, unsigned modifiers,
                 struct key_state *state, const uint16_t *want, size_t want_length)
{
    uint16_t out[ROOM + 1];
    for (size_t i = 0; i <= ROOM; i++)
        out[i] = SENTINEL;
    size_t length = key_layout_translate(layout, (uint16_t)key, modifiers, state, out);
    if (length != want_length || length > ROOM)
        return 0;
    for (size_t i = 0; i < length; i++) {
        if (out[i] != want[i])
            return 0;
    }
    return out[length] == SENTINEL;
}
#define U(...) (const uint16_t[]){__VA_ARGS__}, sizeof((const uint16_t[]){__VA_ARGS__}) / 2
#define NOTHING (const uint16_t[]){0}, 0
#define GIVES(key, modifiers, state, ...)                                                          \
    CHECK(gives(&fixture_layout, (key), (unsigned)(modifiers), (state), __VA_ARGS__))

static int waits(const struct key_state *state, const uint16_t *want, size_t want_length)
{
    if (state->pending_length != want_length)
        return 0;
    for (size_t i = 0; i < KEY_LAYOUT_PENDING_MAX; i++) {
        // "All zero is nothing waits": the units after the waiting ones stay zero.
        if (state->pending[i] != (i < want_length ? want[i] : 0))
            return 0;
    }
    return 1;
}

// ---- keys that are the same in every layout ----

static const struct {
    uint8_t key_code;
    uint16_t character;
} fixed_keys[] = {
    {0x24, 0x000D}, {0x30, 0x0009}, {0x33, 0x007F}, {0x35, 0x001B}, // Return Tab Delete Escape
    {0x41, '.'},    {0x43, '*'},    {0x45, '+'},    {0x47, 0xF739}, // keypad . * + Clear
    {0x4B, '/'},    {0x4C, 0x0003}, {0x4E, '-'},    {0x51, '='},    // keypad / Enter - =
    {0x52, '0'},    {0x53, '1'},    {0x54, '2'},    {0x55, '3'},    {0x56, '4'},
    {0x57, '5'},    {0x58, '6'},    {0x59, '7'},    {0x5B, '8'},    {0x5C, '9'},
    {0x7A, 0xF704}, {0x78, 0xF705}, {0x63, 0xF706}, {0x76, 0xF707}, // F1 F2 F3 F4
    {0x60, 0xF708}, {0x61, 0xF709}, {0x62, 0xF70A}, {0x64, 0xF70B}, // F5 F6 F7 F8
    {0x65, 0xF70C}, {0x6D, 0xF70D}, {0x67, 0xF70E}, {0x6F, 0xF70F}, // F9 F10 F11 F12
    {0x69, 0xF710}, {0x6B, 0xF711}, {0x71, 0xF712}, {0x6A, 0xF713}, // F13 F14 F15 F16
    {0x40, 0xF714}, {0x4F, 0xF715}, {0x50, 0xF716}, {0x5A, 0xF717}, // F17 F18 F19 F20
    {0x72, 0xF746}, {0x73, 0xF729}, {0x74, 0xF72C}, {0x75, 0xF728}, // Help Home PageUp Del
    {0x77, 0xF72B}, {0x79, 0xF72D},                                 // End PageDown
    {0x7B, 0xF702}, {0x7C, 0xF703}, {0x7D, 0xF701}, {0x7E, 0xF700}, // Left Right Down Up
};
#define FIXED_COUNT (sizeof fixed_keys / sizeof fixed_keys[0])

static void fixed(void)
{
    CHECK(FIXED_COUNT == 52);
    // Every combination of the five modifiers, so every layer and every fallback.
    for (unsigned combination = 0; combination < 32; combination++) {
        unsigned modifiers = combination << 16;
        for (size_t i = 0; i < FIXED_COUNT; i++) {
            uint16_t out[KEY_LAYOUT_OUTPUT_MAX] = {SENTINEL, SENTINEL};
            uint16_t want = fixed_keys[i].character;
            if (fixed_keys[i].key_code == 0x30 && (modifiers & SHIFT) != 0)
                want = 0x0019; // Shift-Tab
            CHECK(key_layout_fixed(fixed_keys[i].key_code, modifiers, out) == 1);
            CHECK(out[0] == want && out[1] == SENTINEL);
            GIVES(fixed_keys[i].key_code, modifiers, NULL, U(want));
            // Bits that are no modifier of a layer change nothing.
            GIVES(fixed_keys[i].key_code, modifiers | 0x8020FFFFu, NULL, U(want));
        }
    }
    // Every other key code is not fixed, and `out` is left alone.
    for (unsigned key = 0; key < 300; key++) {
        uint16_t out[KEY_LAYOUT_OUTPUT_MAX] = {SENTINEL};
        int is_fixed = 0;
        for (size_t i = 0; i < FIXED_COUNT; i++)
            is_fixed = is_fixed || fixed_keys[i].key_code == key;
        if (!is_fixed)
            CHECK(key_layout_fixed((uint16_t)key, SHIFT, out) == 0 && out[0] == SENTINEL);
    }
    uint16_t out[KEY_LAYOUT_OUTPUT_MAX];
    CHECK(key_layout_fixed(0xFFFF, 0, out) == 0);
    // The fixture maps Return's key code to "X" and "Y"; a layout cannot change a fixed key.
    GIVES(K_RETURN, 0, NULL, U(0x0D));
    GIVES(K_RETURN, SHIFT, NULL, U(0x0D));
}

// ---- the layer ----

static void layer_choice(void)
{
    const struct key_layout *f = &fixture_layout;

    CHECK(f->layer_count == 6);
    CHECK(strcmp(f->locale, "und-t-k0-fixture") == 0);
    // A rule matches.
    CHECK(key_layout_layer(f, 0) == 0);
    CHECK(key_layout_layer(f, SHIFT) == 1);
    CHECK(key_layout_layer(f, SHIFT | CAPS) == 1); // caps?
    CHECK(key_layout_layer(f, CAPS) == 2);
    CHECK(key_layout_layer(f, OPT) == 3);
    CHECK(key_layout_layer(f, OPT | SHIFT) == 4);
    CHECK(key_layout_layer(f, OPT | SHIFT | CAPS) == 4);
    CHECK(key_layout_layer(f, CTRL) == 5);
    CHECK(key_layout_layer(f, CTRL | CAPS) == 5);
    CHECK(key_layout_layer(f, CTRL | SHIFT) == 5);
    CHECK(key_layout_layer(f, CTRL | CAPS | SHIFT) == 5);
    CHECK(key_layout_layer(f, CTRL | OPT) == 5);       // the second alternative, ctrlL+opt+cmd?
    CHECK(key_layout_layer(f, CTRL | OPT | CMD) == 5); // matched with Command, not by fallback
    // Only the five bits count.
    CHECK(key_layout_layer(f, 0x8020FFFFu) == 0);
    CHECK(key_layout_layer(f, SHIFT | 0x8020FFFFu) == 1);
    // No rule matches: Command goes first,
    CHECK(key_layout_layer(f, CMD) == 0);
    CHECK(key_layout_layer(f, CMD | SHIFT) == 1);
    CHECK(key_layout_layer(f, CMD | CAPS) == 2);
    CHECK(key_layout_layer(f, CMD | OPT) == 3);
    CHECK(key_layout_layer(f, CMD | CTRL) == 5);
    CHECK(key_layout_layer(f, CMD | CTRL | SHIFT) == 5);
    // then Control,
    CHECK(key_layout_layer(f, CTRL | OPT | SHIFT) == 4);
    CHECK(key_layout_layer(f, CMD | CTRL | OPT | SHIFT | CAPS) == 4);
    // then Option.
    CHECK(key_layout_layer(f, OPT | CAPS) == 2);
    CHECK(key_layout_layer(f, CMD | OPT | CAPS) == 2);
    CHECK(key_layout_layer(f, CTRL | OPT | CAPS) == 2);
}

// A table by hand, where the order of the fallback and the order of the transforms decide
// the answer. Key 0 gives the digit of its layer.
static const uint16_t hand_text[] = {'0', '1', '2', '3', '4',   '^', 'a', 0x301,
                                     'x', 'y', '^', 'a', 0x301, 'x', 'a'};
static const struct key_layer_rule hand_rules[] = {
    {0, 0}, {CMD, 0}, {CTRL, 0}, {OPT, 0}, {CMD | SHIFT, 0}};
static const struct key_layer hand_layers[] = {
    {0,
     1,
     {[0] = {0, 1, false},   // "0"
      [1] = {5, 1, true},    // "^", dead
      [2] = {6, 1, false},   // "a"
      [3] = {6, 2, false},   // "a" and a combining acute
      [4] = {5, 4, true},    // "^a" acute "x", dead: as much as can wait
      [5] = {0, 8, false}}}, // eight units
    {1, 1, {[0] = {1, 1, false}}},
    {2, 1, {[0] = {2, 1, false}}},
    {3, 1, {[0] = {3, 1, false}}},
    {4, 1, {[0] = {4, 1, false}}},
};
static const struct key_transform hand_transforms[] = {
    {5, 8, 2, 1},  // "^a" to "x"
    {5, 9, 3, 1},  // "^a" acute to "y": "^a" is its prefix and comes first
    {10, 9, 5, 1}, // "^a" acute "xa" to "y"
};
static const struct key_layout hand = {
    .locale = "und-hand",
    .rules = hand_rules,
    .layers = hand_layers,
    .transforms = hand_transforms,
    .text = hand_text,
    .text_length = 15,
    .rule_count = 5,
    .layer_count = 5,
    .transform_count = 3,
};

static void fallback_order(void)
{
    CHECK(key_layout_valid(&hand));
    CHECK(key_layout_layer(&hand, 0) == 0);
    CHECK(key_layout_layer(&hand, CMD) == 1);
    CHECK(key_layout_layer(&hand, CTRL) == 2);
    CHECK(key_layout_layer(&hand, OPT) == 3);
    CHECK(key_layout_layer(&hand, CMD | SHIFT) == 4);
    // Command before Control: Control's layer is left, not Command's.
    CHECK(key_layout_layer(&hand, CMD | CTRL) == 2);
    // Control before Option.
    CHECK(key_layout_layer(&hand, CTRL | OPT) == 3);
    CHECK(key_layout_layer(&hand, CMD | OPT) == 3);
    CHECK(key_layout_layer(&hand, CMD | CTRL | OPT) == 3);
    // Nothing matches after all three are out: layer 0.
    CHECK(key_layout_layer(&hand, SHIFT) == 0);
    CHECK(key_layout_layer(&hand, CAPS) == 0);
    CHECK(key_layout_layer(&hand, CTRL | SHIFT) == 0);
    CHECK(key_layout_layer(&hand, OPT | SHIFT) == 0);
    CHECK(key_layout_layer(&hand, CMD | OPT | SHIFT) == 0);
    // Command stays out when Control goes: Command-Shift's layer is not come back to.
    CHECK(key_layout_layer(&hand, CMD | CTRL | SHIFT) == 0);
    CHECK(gives(&hand, 0, CMD | CTRL, NULL, U('2')));
    CHECK(gives(&hand, 0, CMD | CTRL | SHIFT, NULL, U('0')));

    // A transform and the one it is a prefix of are both found.
    struct key_state state = {{0}, 0};
    CHECK(gives(&hand, 1, 0, &state, NOTHING) && waits(&state, U('^')));
    CHECK(gives(&hand, 2, 0, &state, U('x')) && waits(&state, NOTHING));
    CHECK(gives(&hand, 1, 0, &state, NOTHING));
    CHECK(gives(&hand, 3, 0, &state, U('y')) && waits(&state, NOTHING));
    // The longest dead key and the longest output fill `out` exactly.
    CHECK(gives(&hand, 4, 0, &state, NOTHING) && waits(&state, U('^', 'a', 0x301, 'x')));
    CHECK(gives(&hand, 2, 0, &state, U('y')) && waits(&state, NOTHING));
    CHECK(gives(&hand, 4, 0, &state, NOTHING));
    CHECK(gives(&hand, 5, 0, &state,
                U('^', 'a', 0x301, 'x', '0', '1', '2', '3', '4', '^', 'a', 0x301)) &&
          waits(&state, NOTHING));
    CHECK(gives(&hand, 4, 0, NULL, U('^', 'a', 0x301, 'x')));
}

// ---- what a key gives, without a state ----

static void characters(void)
{
    // The base layer. A dead key gives its own character when no state is given.
    GIVES(K_A, 0, NULL, U('a'));
    GIVES(K_S, 0, NULL, U('s'));
    GIVES(K_D, 0, NULL, U('d'));
    GIVES(K_F, 0, NULL, NOTHING); // no map in this layer
    GIVES(K_B, 0, NULL, U('b'));
    GIVES(K_Q, 0, NULL, U('q'));
    GIVES(K_W, 0, NULL, U('w'));
    GIVES(K_E, 0, NULL, U('e'));
    GIVES(K_1, 0, NULL, U('1'));
    GIVES(K_2, 0, NULL, U('2'));
    GIVES(K_SPACE, 0, NULL, U(' '));
    GIVES(K_ACCENT, 0, NULL, U('^'));
    GIVES(K_UNUSED, 0, NULL, NOTHING); // on the keyboard, in no keyMap
    GIVES(5, 0, NULL, NOTHING);        // not on the fixture's keyboard
    GIVES(127, 0, NULL, NOTHING);
    // Key codes from 128 give nothing.
    GIVES(128, 0, NULL, NOTHING);
    GIVES(129, SHIFT, NULL, NOTHING);
    GIVES(256, 0, NULL, NOTHING); // not key code 0 again
    GIVES(0xFFFF, OPT, NULL, NOTHING);
    // shift+caps?
    GIVES(K_A, SHIFT, NULL, U('A'));
    GIVES(K_F, SHIFT, NULL, U('F'));
    GIVES(K_1, SHIFT, NULL, U('!'));
    GIVES(K_2, SHIFT | CAPS, NULL, U('@'));
    GIVES(K_ACCENT, SHIFT, NULL, U('~'));
    // caps
    GIVES(K_A, CAPS, NULL, U('A'));
    GIVES(K_1, CAPS, NULL, U('1'));
    GIVES(K_F, CAPS, NULL, NOTHING);
    GIVES(K_ACCENT, CAPS, NULL, U('^'));
    // opt
    GIVES(K_A, OPT, NULL, U(0xE5));
    GIVES(K_S, OPT, NULL, U(0xDF));
    GIVES(K_D, OPT, NULL, U(0x2202));
    GIVES(K_F, OPT, NULL, U(0x192));
    GIVES(K_B, OPT, NULL, NOTHING); // to=""
    GIVES(K_Q, OPT, NULL, U(0x153));
    GIVES(K_W, OPT, NULL, U('^'));
    GIVES(K_E, OPT, NULL, U(0xB4));
    GIVES(K_1, OPT, NULL, U(0xA1));
    GIVES(K_2, OPT, NULL, U(0x20AC));
    GIVES(K_SPACE, OPT, NULL, U(0xA0)); // \u{A0}
    GIVES(K_ACCENT, OPT, NULL, U('`'));
    // opt+shift+caps?
    GIVES(K_ACCENT, OPT | SHIFT, NULL, U('\\')); // a backslash alone
    GIVES(K_1, OPT | SHIFT, NULL, U(0x2044));
    GIVES(K_2, OPT | SHIFT, NULL, U(0x20AC, 0x20AC));
    GIVES(K_Q, OPT | SHIFT, NULL, U(0x152));
    GIVES(K_W, OPT | SHIFT, NULL, NOTHING);
    GIVES(K_E, OPT | SHIFT, NULL, U(0xB4));
    GIVES(K_A, OPT | SHIFT, NULL, U(0xC5));
    GIVES(K_S, OPT | SHIFT, NULL, U('S', 'S'));
    GIVES(K_S, OPT | SHIFT | CAPS, NULL, U('S', 'S'));
    GIVES(K_D, OPT | SHIFT, NULL, U(0xD835, 0xDD3B)); // U+1D53B as a surrogate pair
    GIVES(K_B, OPT | SHIFT, NULL, U(0x2013));         // &#x2013;
    GIVES(K_SPACE, OPT | SHIFT, NULL, U(' '));
    // ctrl, by either alternative
    GIVES(K_A, CTRL, NULL, U(0x01));
    GIVES(K_S, CTRL | SHIFT, NULL, U(0x13));
    GIVES(K_D, CTRL | CAPS, NULL, U(0x04));
    GIVES(K_Q, CTRL | OPT, NULL, U(0x11));
    GIVES(K_Q, CTRL | OPT | CMD, NULL, U(0x11));
    GIVES(K_W, CTRL, NULL, NOTHING);
    GIVES(K_ACCENT, CTRL, NULL, U('^'));
    // Through the fallback.
    GIVES(K_A, CMD, NULL, U('a'));
    GIVES(K_A, CMD | SHIFT, NULL, U('A'));
    GIVES(K_A, CMD | CTRL, NULL, U(0x01));
    GIVES(K_A, CTRL | OPT | SHIFT, NULL, U(0xC5));
    GIVES(K_A, OPT | CAPS, NULL, U('A'));
}

// ---- dead keys ----

static void dead_keys(void)
{
    struct key_state state = {{0}, 0};

    // Nothing waits: a dead key is stored and gives nothing.
    GIVES(K_ACCENT, 0, &state, NOTHING);
    CHECK(waits(&state, U('^')));
    // The matching key gives the transform's `to`; nothing waits afterwards.
    GIVES(K_A, 0, &state, U(0xE2));
    CHECK(waits(&state, NOTHING));
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_A, SHIFT, &state, U(0xC2));
    GIVES(K_ACCENT, CAPS, &state, NOTHING); // the caps layer's is dead too
    CHECK(waits(&state, U('^')));
    GIVES(K_E, 0, &state, U(0xEA));
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_S, 0, &state, U(0x15D)); // from="^\u{73}"
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_Q, 0, &state, U('q', 0x302)); // two code points
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_SPACE, 0, &state, U('^'));
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_D, OPT | SHIFT, &state, U(0xD835, 0xDD3B, 0x302)); // a surrogate pair in `from`
    CHECK(waits(&state, NOTHING));

    GIVES(K_ACCENT, SHIFT, &state, NOTHING);
    CHECK(waits(&state, U('~')));
    GIVES(K_A, 0, &state, U(0xE3));
    GIVES(K_ACCENT, SHIFT | CAPS, &state, NOTHING);
    GIVES(K_SPACE, 0, &state, U('~'));

    GIVES(K_E, OPT, &state, NOTHING);
    CHECK(waits(&state, U(0xB4)));
    GIVES(K_E, 0, &state, U(0xE9));
    GIVES(K_E, OPT, &state, NOTHING);
    GIVES(K_A, 0, &state, U(0xE1));
    GIVES(K_E, OPT, &state, NOTHING);
    GIVES(K_D, 0, &state, U(0xD835, 0xDCB9)); // U+1D4B9
    GIVES(K_E, OPT, &state, NOTHING);
    GIVES(K_E, SHIFT, &state, U(0x45, 0x301, 0x302)); // \u{45 301 302}
    GIVES(K_E, OPT, &state, NOTHING);
    GIVES(K_SPACE, 0, &state, U(0xB4));
    CHECK(waits(&state, NOTHING));

    // A key that matches no transform: the waiting units, then its own.
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_B, 0, &state, U('^', 'b'));
    CHECK(waits(&state, NOTHING));
    GIVES(K_ACCENT, SHIFT, &state, NOTHING);
    GIVES(K_E, 0, &state, U('~', 'e')); // "^e" is a transform, "~e" is not
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_S, OPT | SHIFT, &state, U('^', 'S', 'S'));
    CHECK(waits(&state, NOTHING));

    // A fixed key gives up what waits, then its own.
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_RETURN, 0, &state, U('^', 0x0D));
    CHECK(waits(&state, NOTHING));
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(0x30, SHIFT, &state, U('^', 0x19));
    CHECK(waits(&state, NOTHING));
    GIVES(K_E, OPT, &state, NOTHING);
    GIVES(0x7E, CMD, &state, U(0xB4, 0xF700));
    CHECK(waits(&state, NOTHING));
    GIVES(K_RETURN, 0, &state, U(0x0D)); // and alone when nothing waits
    CHECK(waits(&state, NOTHING));

    // A key with no character leaves the state as it is.
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_F, 0, &state, NOTHING);
    CHECK(waits(&state, U('^')));
    GIVES(K_UNUSED, 0, &state, NOTHING);
    GIVES(K_B, OPT, &state, NOTHING);
    GIVES(128, 0, &state, NOTHING);
    GIVES(0xFFFF, 0, &state, NOTHING);
    CHECK(waits(&state, U('^')));
    GIVES(K_A, 0, &state, U(0xE2));
    CHECK(waits(&state, NOTHING));
    GIVES(K_F, 0, &state, NOTHING); // and when nothing waits
    CHECK(waits(&state, NOTHING));

    // Another dead key: nothing waits afterwards, with a transform or without.
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_ACCENT, 0, &state, U(0x2C6)); // "^^", to="&#710;"
    CHECK(waits(&state, NOTHING));
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_ACCENT, SHIFT, &state, U('^', '~'));
    CHECK(waits(&state, NOTHING));
    GIVES(K_E, OPT, &state, NOTHING);
    GIVES(K_ACCENT, 0, &state, U(0xB4, '^'));
    CHECK(waits(&state, NOTHING));

    // transform="no": the same character, but the key does not wait.
    GIVES(K_W, OPT, &state, U('^'));
    CHECK(waits(&state, NOTHING));
    GIVES(K_E, OPT | SHIFT, &state, U(0xB4));
    CHECK(waits(&state, NOTHING));
    GIVES(K_ACCENT, CTRL, &state, U('^'));
    CHECK(waits(&state, NOTHING));
    // It still ends a sequence, as any key's output does.
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_W, OPT, &state, U(0x2C6));
    CHECK(waits(&state, NOTHING));
    // A character that begins no transform is not dead.
    GIVES(K_ACCENT, OPT, &state, U('`'));
    GIVES(K_A, 0, &state, U('a'));
    CHECK(waits(&state, NOTHING));

    // Without a state nothing is read from one or kept: each press stands alone.
    GIVES(K_ACCENT, 0, NULL, U('^'));
    GIVES(K_A, 0, NULL, U('a'));
    GIVES(K_ACCENT, 0, &state, NOTHING);
    GIVES(K_A, 0, NULL, U('a'));
    CHECK(waits(&state, U('^')));
    GIVES(K_A, 0, &state, U(0xE2));
}

// ---- the generated table, and the same table broken by hand ----

static void generated(void)
{
    const struct key_layout *f = &fixture_layout;

    CHECK(key_layout_valid(f));
    // "shift+caps?" and so on: one rule each, and two for the two Control alternatives.
    CHECK(f->rule_count == 7);
    CHECK(f->layers[1].rule_count == 1 && f->layers[5].rule_count == 2);
    const struct key_layer_rule *rule = &f->rules[f->layers[1].rule_first];
    CHECK(rule->required == SHIFT && rule->optional == CAPS);
    rule = &f->rules[f->layers[5].rule_first];
    CHECK(rule->required == CTRL && rule->optional == (CAPS | SHIFT));
    CHECK(rule[1].required == (CTRL | OPT) && rule[1].optional == CMD); // ctrlL is Control

    // Fifteen transforms, by UTF-16 code unit: 5E, then 7E, then B4.
    CHECK(f->transform_count == 15);
    static const uint16_t order[15][3] = {
        {'^', ' '},  {'^', 'A'},  {'^', '^'},  {'^', 'a'},
        {'^', 'e'},  {'^', 'q'},  {'^', 's'},  {'^', 0xD835, 0xDD3B},
        {'~', ' '},  {'~', 'a'},  {0xB4, ' '}, {0xB4, 'E'},
        {0xB4, 'a'}, {0xB4, 'd'}, {0xB4, 'e'}};
    for (uint32_t i = 0; i < 15 && i < f->transform_count; i++) {
        const struct key_transform *transform = &f->transforms[i];
        uint8_t length = order[i][2] != 0 ? 3 : 2;
        CHECK(transform->from_length == length);
        CHECK(transform->from_length <= 3 &&
              memcmp(f->text + transform->from_offset, order[i], length * 2u) == 0);
    }
    // Dead is where the output begins a transform and the map does not say no.
    CHECK(f->layers[0].keys[K_ACCENT].dead);
    CHECK(f->layers[1].keys[K_ACCENT].dead);
    CHECK(f->layers[2].keys[K_ACCENT].dead);
    CHECK(f->layers[3].keys[K_E].dead);
    CHECK(!f->layers[3].keys[K_W].dead);
    CHECK(!f->layers[3].keys[K_ACCENT].dead);
    CHECK(!f->layers[4].keys[K_E].dead);
    CHECK(!f->layers[5].keys[K_ACCENT].dead);
    unsigned dead = 0;
    for (size_t l = 0; l < f->layer_count; l++) {
        for (size_t k = 0; k < KEY_LAYOUT_KEYS; k++)
            dead += f->layers[l].keys[k].dead;
    }
    CHECK(dead == 4);
}

enum { COPY_LAYERS = 6, COPY_RULES = 7, COPY_TRANSFORMS = 15, COPY_TEXT = 256 };
struct copy {
    struct key_layout layout;
    struct key_layer layers[COPY_LAYERS];
    struct key_layer_rule rules[COPY_RULES];
    struct key_transform transforms[COPY_TRANSFORMS];
    uint16_t text[COPY_TEXT];
};

// A copy of the fixture's table that can be written to.
static void fresh(struct copy *copy)
{
    const struct key_layout *f = &fixture_layout;
    memcpy(copy->layers, f->layers, sizeof copy->layers);
    memcpy(copy->rules, f->rules, sizeof copy->rules);
    memcpy(copy->transforms, f->transforms, sizeof copy->transforms);
    memset(copy->text, 0, sizeof copy->text);
    memcpy(copy->text, f->text, f->text_length * sizeof f->text[0]);
    copy->layout = *f;
    copy->layout.layers = copy->layers;
    copy->layout.rules = copy->rules;
    copy->layout.transforms = copy->transforms;
    copy->layout.text = copy->text;
}

// Each break is one change to a fresh copy, which must then be refused.
#define BROKEN(change)                                                                             \
    do {                                                                                           \
        fresh(&copy);                                                                              \
        change;                                                                                    \
        CHECK(!key_layout_valid(&copy.layout));                                                    \
    } while (0)

static void broken(void)
{
    static struct copy copy;
    const struct key_layout *f = &fixture_layout;
    struct key_layout *layout = &copy.layout;

    CHECK(!key_layout_valid(NULL));
    // The copy must be able to hold the fixture, or the breaks below test nothing.
    CHECK(f->layer_count == COPY_LAYERS && f->rule_count == COPY_RULES &&
          f->transform_count == COPY_TRANSFORMS && f->text_length <= COPY_TEXT - 16u);
    if (failed != 0)
        return;
    fresh(&copy);
    CHECK(key_layout_valid(layout));
    uint32_t text_length = f->text_length;

    // A key's offset or length outside the text.
    BROKEN(copy.layers[0].keys[K_A].offset = text_length);
    BROKEN(copy.layers[5].keys[K_A].offset = 0xFFFFFFFFu);
    BROKEN(copy.layers[3].keys[K_A].offset = text_length + 1);
    BROKEN(copy.layers[2].keys[K_A].length = KEY_LAYOUT_OUTPUT_MAX + 1);
    BROKEN(copy.layers[0].keys[5].offset = text_length + 1); // also of a key with no character
    BROKEN(layout->text_length = text_length - 1);
    BROKEN(layout->text_length = 0);
    BROKEN(layout->text = NULL);
    fresh(&copy); // eight units inside the text are a length a key may have
    copy.layers[0].keys[K_A].offset = 0;
    copy.layers[0].keys[K_A].length = KEY_LAYOUT_OUTPUT_MAX;
    CHECK(key_layout_valid(layout));
    // A dead key that a key_state cannot hold, or with nothing to wait.
    BROKEN((copy.layers[0].keys[K_A].offset = 0, copy.layers[0].keys[K_A].length = 5,
            copy.layers[0].keys[K_A].dead = true));
    BROKEN(copy.layers[0].keys[5].dead = true);
    fresh(&copy);
    copy.layers[0].keys[K_A].offset = 0;
    copy.layers[0].keys[K_A].length = KEY_LAYOUT_PENDING_MAX;
    copy.layers[0].keys[K_A].dead = true;
    CHECK(key_layout_valid(layout));

    // Rules: required and optional overlap, or name what is no modifier of a layer.
    BROKEN(copy.rules[1].optional |= SHIFT);
    BROKEN(copy.rules[0].optional = 1);
    BROKEN(copy.rules[6].required |= 1u << 21);
    // A layer's rules outside `rules`, or none.
    BROKEN(copy.layers[3].rule_first = COPY_RULES);
    BROKEN(copy.layers[3].rule_first = 0xFFFF);
    BROKEN(copy.layers[5].rule_count = 3);
    BROKEN((copy.layers[2].rule_first = 0, copy.layers[2].rule_count = COPY_RULES + 1));
    BROKEN(copy.layers[4].rule_count = 0);
    BROKEN(layout->rule_count = COPY_RULES - 1);
    BROKEN(layout->rules = NULL);
    BROKEN(layout->layers = NULL);
    BROKEN(layout->layer_count = 0);
    // Layer 0 is the one without modifiers.
    BROKEN(copy.rules[0].required = SHIFT);

    // Transforms: not sorted, not unique, or outside the text or their lengths.
    BROKEN((copy.transforms[0] = f->transforms[1], copy.transforms[1] = f->transforms[0]));
    BROKEN((copy.transforms[13] = f->transforms[14], copy.transforms[14] = f->transforms[13]));
    BROKEN(copy.transforms[7] = f->transforms[6]);
    BROKEN(copy.transforms[14].from_offset = text_length - 1);
    BROKEN(copy.transforms[14].from_offset = 0xFFFFFFFFu);
    BROKEN(copy.transforms[0].to_offset = text_length);
    BROKEN(copy.transforms[0].to_offset = 0xFFFFFFF0u);
    BROKEN(copy.transforms[0].from_length = 1);
    BROKEN(copy.transforms[14].from_length = KEY_LAYOUT_PENDING_MAX + KEY_LAYOUT_OUTPUT_MAX + 1);
    BROKEN(copy.transforms[3].to_length = 0);
    BROKEN(copy.transforms[3].to_length = KEY_LAYOUT_OUTPUT_MAX + 1);
    BROKEN(layout->transforms = NULL);
    // None at all is a layout without dead keys.
    fresh(&copy);
    layout->transform_count = 0;
    layout->transforms = NULL;
    CHECK(key_layout_valid(layout));
    CHECK(gives(layout, K_A, 0, NULL, U('a')));

    // A prefix comes before what it begins.
    struct key_transform reversed[3] = {hand_transforms[1], hand_transforms[0], hand_transforms[2]};
    struct key_layout other = hand;
    other.transforms = reversed;
    CHECK(!key_layout_valid(&other));
}

int main(void)
{
    fixed();
    layer_choice();
    fallback_order();
    characters();
    dead_keys();
    generated();
    broken();
    printf("appkit_keylayout: %u checks, %u failed\n", checks, failed);
    return failed != 0;
}
