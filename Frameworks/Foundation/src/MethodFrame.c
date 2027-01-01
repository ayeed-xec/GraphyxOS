/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "MethodFrame.h"

#include "LibSystem.h"
#include <stdint.h>

static size_t align_up(size_t value, size_t alignment)
{
    if (alignment < 1)
        alignment = 1;
    return (value + alignment - 1) & ~(alignment - 1);
}

static void clear_place(struct frame_place *place)
{
    memset(place, 0, sizeof(*place));
    place->slot = FRAME_SLOT_NONE;
}

static void add_piece(struct frame_place *place, size_t offset, size_t value_offset, size_t size,
                      bool vector)
{
    struct frame_piece *const piece = &place->pieces[place->piece_count++];

    piece->vector = vector;
    piece->offset = (unsigned short)offset;
    piece->value_offset = (unsigned char)value_offset;
    piece->size = (unsigned char)size;
}

void frame_value_scalar(struct frame_value *value, size_t size, size_t alignment,
                        enum frame_scalar_kind kind)
{
    memset(value, 0, sizeof(*value));
    value->size = size;
    value->alignment = alignment;
    if (size > 0) {
        value->count = 1;
        value->scalars[0].size = (unsigned char)size;
        value->scalars[0].kind = (unsigned char)kind;
    }
}

void frame_write_pieces(unsigned char *block, const struct frame_place *place, const void *source)
{
    for (unsigned i = 0; i < place->piece_count; i++) {
        const struct frame_piece *const piece = &place->pieces[i];

        if (piece->vector && piece->size < 16)
            memset(block + piece->offset, 0, 16);
        memcpy(block + piece->offset, (const unsigned char *)source + piece->value_offset,
               piece->size);
    }
}

void frame_read_pieces(const unsigned char *block, const struct frame_place *place,
                       void *destination)
{
    for (unsigned i = 0; i < place->piece_count; i++) {
        const struct frame_piece *const piece = &place->pieces[i];

        memcpy((unsigned char *)destination + piece->value_offset, block + piece->offset,
               piece->size);
    }
}

/* Takes `size` bytes of the stack at `alignment` and gives where they begin. Past
   FRAME_MOST_STACK nothing is taken, so no sum of sizes that a type string names can wrap. */
static size_t take_stack(struct frame_state *state, size_t size, size_t alignment)
{
    size_t const at = align_up(state->stack, alignment);

    if (size > FRAME_MOST_STACK || at > FRAME_MOST_STACK - size) {
        state->too_long = true;
        return 0;
    }
    state->stack = at + size;
    return at;
}

size_t frame_length(const struct frame_rules *rules, const struct frame_state *state)
{
    return rules->stack_base + align_up(state->stack, 8);
}

/*
 * arm64, as Apple documents it in "Writing ARM64 code for Apple platforms": the procedure call
 * standard for the Arm 64-bit architecture, except that an argument on the stack takes its own
 * size at its own alignment and not a multiple of 8 bytes.
 */

enum {
    ARM64_GENERAL = 8,
    ARM64_VECTOR = 8,
    ARM64_RESULT_ADDRESS = 64,
    ARM64_VECTOR_BASE = 80,
    ARM64_STACK_BASE = 224,
    ARM64_RESULT_VECTOR_BASE = 16,
};

/* The count of members of a homogeneous floating-point aggregate, or of a floating scalar 1;
   0 for anything else. */
static unsigned arm64_float_members(const struct frame_value *value)
{
    if (value->count < 1 || value->count > 4 || value->size > FRAME_MOST_SCALARS)
        return 0;
    for (unsigned i = 0; i < value->count; i++) {
        if (value->scalars[i].kind != FRAME_SCALAR_FLOAT ||
            value->scalars[i].size != value->scalars[0].size)
            return 0;
    }
    /* Padding between the members, as an alignment attribute gives, makes it an ordinary
       aggregate. */
    if (value->size != (size_t)value->count * value->scalars[0].size)
        return 0;
    return value->count;
}

static void arm64_on_stack(struct frame_state *state, size_t size, size_t alignment,
                           struct frame_place *place)
{
    size_t const at = take_stack(state, size, alignment > 16 ? 16 : alignment);

    place->slot = FRAME_SLOT_STACK;
    place->offset = (long)(ARM64_STACK_BASE + at);
    place->size = (long)size;
}

static void arm64_argument(struct frame_state *state, const struct frame_value *value,
                           struct frame_place *place)
{
    unsigned const members = arm64_float_members(value);

    clear_place(place);
    if (value->size == 0) {
        if (value->aggregate) {
            /* An aggregate without a member takes no register. It is printed as a vector slot
               of no size. */
            place->slot = FRAME_SLOT_VECTOR;
            place->offset = ARM64_VECTOR_BASE + 16 * (long)state->vector;
        }
        return;
    }
    if (members > 0) {
        if (state->vector + members <= ARM64_VECTOR) {
            place->slot = FRAME_SLOT_VECTOR;
            place->offset = ARM64_VECTOR_BASE + 16 * (long)state->vector;
            place->size = 16 * (long)members;
            place->adjust = value->aggregate ? 0 : (long)value->size - 16;
            for (unsigned i = 0; i < members; i++)
                add_piece(place, ARM64_VECTOR_BASE + 16 * (state->vector + i),
                          value->scalars[i].offset, value->scalars[i].size, true);
            state->vector += members;
        }
        else {
            /* None of it goes in registers, and no later floating argument does. */
            state->vector = ARM64_VECTOR;
            arm64_on_stack(state, value->size, value->alignment, place);
        }
        return;
    }
    if (value->size > 16) {
        /* The caller makes a copy and passes its address. No scalar is this large, so this is
           an aggregate whatever the value says, and no size it names reaches the stack. */
        place->indirect = true;
        place->size = 8;
        if (state->general < ARM64_GENERAL) {
            place->slot = FRAME_SLOT_GENERAL;
            place->offset = 8 * (long)state->general;
            state->general++;
        }
        else {
            place->slot = FRAME_SLOT_STACK;
            place->offset = (long)(ARM64_STACK_BASE + take_stack(state, 8, 8));
        }
        return;
    }
    {
        unsigned const registers = (unsigned)((value->size + 7) / 8);
        unsigned first = state->general;

        /* A value aligned to 16 bytes starts in an even register. */
        if (value->alignment >= 16)
            first = (first + 1) & ~1u;
        if (first + registers <= ARM64_GENERAL) {
            place->slot = FRAME_SLOT_GENERAL;
            place->offset = 8 * (long)first;
            place->size = 8 * (long)registers;
            place->adjust = (long)value->size - place->size;
            add_piece(place, 8 * first, 0, value->size, false);
            state->general = first + registers;
        }
        else {
            state->general = ARM64_GENERAL;
            if (value->aggregate) {
                /* As so many words of 8 bytes, which is how the compiler passes one. */
                arm64_on_stack(state, 8 * (size_t)registers, value->alignment >= 16 ? 16 : 8,
                               place);
                place->adjust = (long)value->size - place->size;
            }
            else {
                arm64_on_stack(state, value->size, value->alignment, place);
            }
        }
    }
}

static void arm64_begin(struct frame_state *state, const struct frame_value *result,
                        struct frame_place *place)
{
    unsigned const members = arm64_float_members(result);

    memset(state, 0, sizeof(*state));
    clear_place(place);
    if (result->size == 0) {
        if (result->aggregate) {
            place->slot = FRAME_SLOT_VECTOR;
            place->offset = ARM64_VECTOR_BASE;
        }
        return;
    }
    if (members > 0) {
        place->slot = FRAME_SLOT_VECTOR;
        place->offset = ARM64_VECTOR_BASE;
        place->size = 16 * (long)members;
        place->adjust = result->aggregate ? 0 : (long)result->size - 16;
        for (unsigned i = 0; i < members; i++)
            add_piece(place, ARM64_RESULT_VECTOR_BASE + 16 * i, result->scalars[i].offset,
                      result->scalars[i].size, true);
        return;
    }
    if (result->size > 16) {
        /* Written where x8 says; no argument register is taken. */
        place->indirect = true;
        return;
    }
    place->slot = FRAME_SLOT_GENERAL;
    if (result->aggregate) {
        place->size = (long)result->size;
    }
    else {
        place->size = result->size > 8 ? 16 : 8;
        place->adjust = (long)result->size - place->size;
    }
    add_piece(place, 0, 0, result->size, false);
}

const struct frame_rules frame_rules_arm64 = {
    .register_bytes = 208,
    .stack_base = ARM64_STACK_BASE,
    .handler_result = 224,
    .result_address = ARM64_RESULT_ADDRESS,
    .vector_count = SIZE_MAX,
    .begin = arm64_begin,
    .argument = arm64_argument,
};

/*
 * x86_64: the System V application binary interface, AMD64 architecture processor supplement,
 * section 3.2.3, which macOS follows. A value of up to 16 bytes is cut into two eightbytes, and
 * each is of the class INTEGER if any part of it is an integer, and SSE otherwise. Larger
 * values, and any with a long double, are of the class MEMORY; a long double alone is returned
 * in st0.
 */

enum {
    X86_64_GENERAL = 6,
    X86_64_VECTOR = 8,
    X86_64_VECTOR_COUNT = 48,
    X86_64_VECTOR_BASE = 64,
    X86_64_STACK_BASE = 192,
    X86_64_RESULT_VECTOR_BASE = 16,
    X86_64_RESULT_X87_BASE = 48,
};

enum x86_64_class {
    X86_64_NONE,
    X86_64_INTEGER,
    X86_64_SSE,
    X86_64_MEMORY,
    X86_64_X87,
};

/* The classes of the two eightbytes. X86_64_X87 in the first means a long double alone, or a
   complex one, whose parts `count` gives. */
static void x86_64_classify(const struct frame_value *value, enum x86_64_class classes[2])
{
    classes[0] = X86_64_NONE;
    classes[1] = X86_64_NONE;
    if (value->size == 0)
        return;
    if (value->count >= 1 && value->scalars[0].kind == FRAME_SCALAR_X87) {
        /* long double, and _Complex long double as a result; as arguments both are in
           memory. A struct of one long double is classed as the long double; a struct of two
           is more than two eightbytes without being a vector, so it is in memory. */
        bool all =
            value->count <= (value->aggregate ? 1 : 2) && value->size == (size_t)value->count * 16;
        for (unsigned i = 0; all && i < value->count; i++)
            all = value->scalars[i].kind == FRAME_SCALAR_X87;
        classes[0] = all ? X86_64_X87 : X86_64_MEMORY;
        return;
    }
    if (value->size > 16) {
        classes[0] = X86_64_MEMORY;
        return;
    }
    for (unsigned i = 0; i < value->count; i++) {
        const struct frame_scalar *const scalar = &value->scalars[i];
        size_t const first = scalar->offset / 8;
        size_t const last = (scalar->offset + scalar->size - 1) / 8;

        if (scalar->kind == FRAME_SCALAR_X87 || scalar->offset % scalar->size != 0) {
            /* A long double beside something else, or a member that is not aligned. */
            classes[0] = X86_64_MEMORY;
            classes[1] = X86_64_NONE;
            return;
        }
        for (size_t part = first; part <= last && part < 2; part++) {
            if (scalar->kind == FRAME_SCALAR_INTEGER)
                classes[part] = X86_64_INTEGER;
            else if (classes[part] == X86_64_NONE)
                classes[part] = X86_64_SSE;
        }
    }
    /* Bytes that no member names, as the members of a union would leave: integers. */
    if (classes[0] == X86_64_NONE)
        classes[0] = X86_64_INTEGER;
    if (value->size > 8 && classes[1] == X86_64_NONE)
        classes[1] = X86_64_INTEGER;
}

static void x86_64_on_stack(struct frame_state *state, size_t size, size_t alignment,
                            struct frame_place *place)
{
    size_t const words = size > FRAME_MOST_STACK ? size : align_up(size, 8);
    size_t const at = take_stack(state, words, alignment > 8 ? 16 : 8);

    place->slot = FRAME_SLOT_STACK;
    place->offset = (long)(X86_64_STACK_BASE + at);
    place->size = (long)words;
    place->adjust = (long)size - place->size;
}

static void x86_64_argument(struct frame_state *state, const struct frame_value *value,
                            struct frame_place *place)
{
    enum x86_64_class classes[2];
    unsigned general = 0, vector = 0;

    clear_place(place);
    x86_64_classify(value, classes);
    if (classes[0] == X86_64_NONE)
        return;
    for (unsigned part = 0; part < 2; part++) {
        general += classes[part] == X86_64_INTEGER;
        vector += classes[part] == X86_64_SSE;
    }
    if (classes[0] == X86_64_MEMORY || classes[0] == X86_64_X87 ||
        state->general + general > X86_64_GENERAL || state->vector + vector > X86_64_VECTOR) {
        /* All of it on the stack. The registers that are left stay free for later arguments. */
        x86_64_on_stack(state, value->size, value->alignment, place);
        return;
    }
    for (unsigned part = 0; part < 2 && classes[part] != X86_64_NONE; part++) {
        size_t const size = value->size - 8 * part > 8 ? 8 : value->size - 8 * part;
        size_t offset;

        if (classes[part] == X86_64_INTEGER)
            offset = 8 * (size_t)state->general++;
        else
            offset = X86_64_VECTOR_BASE + 16 * (size_t)state->vector++;
        if (part == 0) {
            place->slot = classes[0] == X86_64_INTEGER ? FRAME_SLOT_GENERAL : FRAME_SLOT_VECTOR;
            place->offset = (long)offset;
        }
        place->size += classes[part] == X86_64_INTEGER ? 8 : 16;
        add_piece(place, offset, 8 * part, size, classes[part] == X86_64_SSE);
    }
    place->adjust = (long)value->size - place->size;
}

static void x86_64_begin(struct frame_state *state, const struct frame_value *result,
                         struct frame_place *place)
{
    enum x86_64_class classes[2];
    unsigned general = 0, vector = 0;

    memset(state, 0, sizeof(*state));
    clear_place(place);
    x86_64_classify(result, classes);
    if (classes[0] == X86_64_NONE)
        return;
    if (classes[0] == X86_64_MEMORY) {
        /* The caller passes the address as the first argument, and gets it back in rax. */
        place->indirect = true;
        state->general = 1;
        return;
    }
    if (classes[0] == X86_64_X87) {
        place->slot = FRAME_SLOT_NONE;
        place->size = (long)result->size;
        place->x87 = result->count == 2 ? 3 : 1;
        for (unsigned i = 0; i < result->count; i++)
            add_piece(place, X86_64_RESULT_X87_BASE + 16 * i, 16 * i, 16, false);
        return;
    }
    for (unsigned part = 0; part < 2 && classes[part] != X86_64_NONE; part++) {
        size_t const size = result->size - 8 * part > 8 ? 8 : result->size - 8 * part;
        size_t offset;

        if (classes[part] == X86_64_INTEGER)
            offset = 8 * (size_t)general++;
        else
            offset = X86_64_RESULT_VECTOR_BASE + 16 * (size_t)vector++;
        if (part == 0) {
            place->slot = classes[0] == X86_64_INTEGER ? FRAME_SLOT_GENERAL : FRAME_SLOT_VECTOR;
            place->offset = classes[0] == X86_64_INTEGER ? 0 : X86_64_VECTOR_BASE;
        }
        place->size += classes[part] == X86_64_INTEGER ? 8 : 16;
        add_piece(place, offset, 8 * part, size, classes[part] == X86_64_SSE);
    }
    place->adjust = (long)result->size - place->size;
}

const struct frame_rules frame_rules_x86_64 = {
    .register_bytes = 192,
    .stack_base = X86_64_STACK_BASE,
    .handler_result = 192,
    .result_address = 0,
    .vector_count = X86_64_VECTOR_COUNT,
    .begin = x86_64_begin,
    .argument = x86_64_argument,
};

const struct frame_rules *frame_rules_native(void)
{
#if defined(__aarch64__)
    return &frame_rules_arm64;
#elif defined(__x86_64__)
    return &frame_rules_x86_64;
#else
    return NULL;
#endif
}
