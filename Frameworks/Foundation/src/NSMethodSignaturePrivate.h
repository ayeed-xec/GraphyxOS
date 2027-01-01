/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSMETHODSIGNATUREPRIVATE_H
#define FOUNDATION_NSMETHODSIGNATUREPRIVATE_H

#include <stdbool.h>
#include <stddef.h>

@class NSMethodSignature;

#pragma GCC visibility push(hidden)

/* Where a value sits in an NSInvocation frame. The frame has the layout macOS uses on arm64:
   argument registers x0-x7 at 0, 8, ..., 56; the indirect return pointer x8 at 64; vector
   registers q0-q7 at 80, 96, ..., 192; arguments passed on the stack from 224. */
enum ns_sig_slot {
    NS_SIG_SLOT_NONE = 0,
    NS_SIG_SLOT_GPR = 1,
    NS_SIG_SLOT_FPR = 2,
    NS_SIG_SLOT_STACK = 3,
};

struct ns_sig_place {
    long offset;
    long size;
    long adjust;
    unsigned char slot;
    bool indirect;
};

/* What an argument or the return value is, for NSInvocation. */
struct ns_sig_arg {
    struct ns_sig_place place;
    size_t size;
    char code;
    bool object;
    bool block;
    bool cstring;
    bool hfa;
    bool unknown;
    unsigned short units;
    unsigned short unit_size;
};

/* The layout of the return value and of argument `index` of `signature`. The pointers stay
   valid while the signature does. Index 0 is the target and 1 the selector. */
const struct ns_sig_arg *_NSMethodSignatureReturnInfo(NSMethodSignature *signature);
const struct ns_sig_arg *_NSMethodSignatureArgumentInfo(NSMethodSignature *signature,
                                                        unsigned long index);
#pragma GCC visibility pop

#endif /* FOUNDATION_NSMETHODSIGNATUREPRIVATE_H */
