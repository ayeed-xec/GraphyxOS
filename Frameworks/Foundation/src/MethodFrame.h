/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Where the procedure call standard of a processor puts the arguments and the result of a C
 * function, in the terms of the frame that NSInvocation keeps and the forwarding handler
 * saves. Plain C without Foundation, and both processors are compiled on every host, so that
 * Tests/host/foundation_frame can check the places anywhere and call through them where the
 * host has the same standard.
 *
 * A frame is the argument registers as the trampoline loads them, then the arguments that go
 * on the stack:
 *
 *   arm64    x0-x7 at 0, x8 (the address of a result in memory) at 64, q0-q7 at 80 in 16 bytes
 *            each, the stack from 224
 *   x86_64   rdi rsi rdx rcx r8 r9 at 0, rax (the count of vector registers in use, which a
 *            variadic function reads) at 48, a word for the trampoline at 56, xmm0-xmm7 at 64
 *            in 16 bytes each, the stack from 192
 *
 * The result registers are a block of their own of FRAME_RESULT_BYTES:
 *
 *   arm64    x0 x1 at 0, q0-q3 at 16
 *   x86_64   rax rdx at 0, xmm0 xmm1 at 16, st0 st1 at 48 in 16 bytes each
 */

#ifndef METHOD_FRAME_H
#define METHOD_FRAME_H

#include <stdbool.h>
#include <stddef.h>

#pragma GCC visibility push(hidden)

enum {
    FRAME_RESULT_BYTES = 80,
    FRAME_MOST_SCALARS = 32,
    FRAME_MOST_PIECES = 4,
};

/* What a scalar is to the standard. */
enum frame_scalar_kind {
    FRAME_SCALAR_INTEGER, /* integers, pointers, and anything else that is not floating */
    FRAME_SCALAR_FLOAT,   /* float and double; on arm64 long double, which is a double there */
    FRAME_SCALAR_X87,     /* long double on x86_64 */
};

struct frame_scalar {
    unsigned short offset;
    unsigned char size;
    unsigned char kind;
};

/* A value to pass. The scalars of an aggregate are all of its members in the order of their
   offsets, with arrays and inner aggregates opened; they are asked for only when the size is at
   most FRAME_MOST_SCALARS bytes, which is more than either standard reads. */
struct frame_value {
    size_t size;
    size_t alignment;
    bool aggregate;
    unsigned char count;
    struct frame_scalar scalars[FRAME_MOST_SCALARS];
};

enum frame_slot {
    FRAME_SLOT_NONE = 0,
    FRAME_SLOT_GENERAL = 1,
    FRAME_SLOT_VECTOR = 2,
    FRAME_SLOT_STACK = 3,
};

/* `size` bytes of the value at `value_offset` are at `offset` of the frame, or for a result of
   the result registers. A value on the stack has no pieces: all of it is at the place's offset. */
struct frame_piece {
    unsigned short offset;
    unsigned char value_offset;
    unsigned char size;
    /* The piece is in a vector register, which is 16 bytes of the block. */
    bool vector;
};

struct frame_place {
    /* The place as NSMethodSignature prints it: the first slot, how much of the frame the value
       takes there, and the value's size less that. */
    long offset;
    long size;
    long adjust;
    unsigned char slot;
    /* An argument: the frame holds the address of a copy. A result: the function writes it
       where the frame's result address says. Then there are no pieces. */
    bool indirect;
    /* A result: bit 0 says that it is left in st0, bit 1 in st1 as well. */
    unsigned char x87;
    unsigned char piece_count;
    struct frame_piece pieces[FRAME_MOST_PIECES];
};

/* The most bytes of arguments on the stack that a frame is made for. */
#define FRAME_MOST_STACK ((size_t)1 << 24)

struct frame_state {
    unsigned general;
    unsigned vector;
    size_t stack;
    /* The arguments on the stack are more than FRAME_MOST_STACK: `stack` stays below it, and
       no frame may be made. */
    bool too_long;
};

struct frame_rules {
    /* The bytes of the registers in a frame, and where the stack arguments begin. */
    size_t register_bytes;
    size_t stack_base;
    /* Where, from the registers it saved, the forwarding handler keeps the result block that
       it loads the result registers from when NSFoundationForward returns NULL. */
    size_t handler_result;
    /* Where the address of a result in memory goes. */
    size_t result_address;
    /* Where the count of vector registers in use goes, or SIZE_MAX if no function reads one. */
    size_t vector_count;
    /* Clears the state and places the result, which may take the first register. */
    void (*begin)(struct frame_state *state, const struct frame_value *result,
                  struct frame_place *place);
    void (*argument)(struct frame_state *state, const struct frame_value *value,
                     struct frame_place *place);
};

extern const struct frame_rules frame_rules_arm64;
extern const struct frame_rules frame_rules_x86_64;

/* The rules of the processor this was compiled for, or NULL. */
const struct frame_rules *frame_rules_native(void);

/* The length of a frame whose arguments are placed. The trampoline copies the stack in words of
   16 bytes, so the memory of a frame is this rounded up to 16. */
size_t frame_length(const struct frame_rules *rules, const struct frame_state *state);

/* Copies a value to its pieces in `block`, which is a frame or a result block, or back. A piece
   in a vector register is written with the rest of that register cleared; a piece in a general
   register touches its own bytes only. */
void frame_write_pieces(unsigned char *block, const struct frame_place *place, const void *source);
void frame_read_pieces(const unsigned char *block, const struct frame_place *place,
                       void *destination);

/* A value that is not an aggregate. */
void frame_value_scalar(struct frame_value *value, size_t size, size_t alignment,
                        enum frame_scalar_kind kind);

#pragma GCC visibility pop

#endif /* METHOD_FRAME_H */
