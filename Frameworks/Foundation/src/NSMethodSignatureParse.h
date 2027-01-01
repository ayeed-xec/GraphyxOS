/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The reader of Objective-C type strings behind NSMethodSignature, in plain C so that it can be
 * run without the Objective-C runtime. It raises nothing: a string it cannot read gives a
 * status and the place of the fault, and NSMethodSignature.m makes the exception from that.
 */

#ifndef FOUNDATION_NSMETHODSIGNATUREPARSE_H
#define FOUNDATION_NSMETHODSIGNATUREPARSE_H

#include <stdbool.h>
#include <stddef.h>

#pragma GCC visibility push(hidden)

/* How deep types may be nested (a pointer, a member and an element each count one). The
   reader calls itself once per level, so a string from outside must not choose the depth. */
#define SIG_MOST_DEPTH 256

/* No struct is larger than this; half the address space, so that sizes also fit in a long. */
#define SIG_MOST_SIZE ((size_t) - 1 / 2)

/* How much a caller may take with sig_parsed_allocate() and still have, for the strings that
   methods have, everything in one allocation. */
#define SIG_ROOM_FOR_CALLER ((size_t)384)

/* The kinds of a type for the frame layout. GPR is one or two integer registers, FPR one
   vector register or the 1 to 4 registers of a homogeneous float aggregate, ARRAY takes no
   register in Foundation's frame and VOID has no size. */
enum sig_kind {
    SIG_VOID,
    SIG_GPR,
    SIG_FPR,
    SIG_STRUCT,
    SIG_ARRAY,
};

struct sig_type {
    /* The encoding as NSMethodSignature gives it out, and what two equal types share. */
    const char *text;
    size_t text_length;
    const char *key;
    size_t size;
    size_t align;
    enum sig_kind kind;
    char code;
    /* The qualifiers in front of the type, all of them; not terminated. */
    const char *mods;
    size_t nmods;
    bool incomplete;
    /* An incomplete struct: one of f, d or D is among the characters after its brace. */
    bool has_float;
    bool is_block;
    bool overflow;
    bool has_bitfield;
    const char *class_name;
    /* The members of a struct, or the one type a pointer points to. */
    struct sig_type **fields;
    size_t *field_offsets;
    size_t nfields;
    int hfa;
    char hfa_base;
    struct sig_type *element;
    size_t count;
};

enum sig_status {
    SIG_OK,
    /* NSGetSizeAndAlignment(): unsupported type encoding spec `character` at `at`. */
    SIG_SIZE_UNSUPPORTED,
    /* NSGetSizeAndAlignment(): malformed `what` spec at `at`. */
    SIG_SIZE_MALFORMED,
    /* An array count that is not a number of the machine, at `at`. */
    SIG_ARRAY_COUNT,
    /* A struct at `at` that is larger than SIG_MOST_SIZE. */
    SIG_STRUCT_SIZE,
    /* signatureWithObjCTypes: unsupported type encoding spec `character` at `at`. */
    SIG_TOP_UNSUPPORTED,
    /* An array as return type: the `length` bytes at `at`. */
    SIG_TOP_RETURN,
    /* An array of less than 1 or more than 65536 elements: the `length` bytes at `at`. */
    SIG_TOP_ARRAY,
    /* Nested more than SIG_MOST_DEPTH levels deep. */
    SIG_TOO_DEEP,
    SIG_NO_MEMORY,
};

struct sig_error {
    enum sig_status status;
    /* Offsets into the string that was read. */
    size_t at;
    size_t length;
    char character;
    const char *what;
};

/* What a type string says. It and everything it points to are one piece of memory. */
struct sig_parsed {
    /* A copy of the string that was read, for a table to keep as its key. */
    const char *types;
    size_t types_length;
    struct sig_type ret;
    struct sig_type *args;
    size_t count;
    bool oneway;
    /* False when the return value or an argument holds, by value, a struct whose size the
       string does not tell (bitfields, or only a name): the places after it are not known. */
    bool callable;
    struct sig_chunk *chunks;
};

/* Reads `types`. Gives NULL and fills `error` when the string is not a method's types. */
struct sig_parsed *sig_parse(const char *types, struct sig_error *error);

/* `size` zeroed bytes that live as long as `parsed`, or NULL when there is no memory. */
void *sig_parsed_allocate(struct sig_parsed *parsed, size_t size);

void sig_parsed_free(struct sig_parsed *parsed);

#ifdef __OBJC__
@class NSMethodSignature;

/* Whether a method with this signature can be called or forwarded: false when the place of an
   argument is not known (see sig_parsed.callable). NSInvocation must not call then. */
bool _NSMethodSignatureIsCallable(NSMethodSignature *signature);
#endif

#pragma GCC visibility pop

#endif /* FOUNDATION_NSMETHODSIGNATUREPARSE_H */
